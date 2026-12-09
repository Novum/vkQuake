/* Source-map editor with perspective and orthographic viewports. */
#include "quakedef.h"
#include "editor_ui.h"
#include "editor_node_inspector.h"
#include "editor_node_ui.h"
#include "editor_node_markers.h"
#include "editor_controls.h"
#include "editor_actions.h"
#include "editor_dialogs.h"
#include "editor_model_preview.h"
#include <float.h>
#include <math.h>

/* The grid that positions snap to: a power of two, changed with [ and ]. */
#define EDITOR_GRID_DEFAULT 16.0f
#define EDITOR_GRID_MIN 1.0f
#define EDITOR_GRID_MAX 256.0f
#define EDITOR_TEXT_EM 11.0f
#define EDITOR_MAX_ZOOM 8.0f
#define EDITOR_MIN_ZOOM 0.0625f
#define EDITOR3D_MAX_FACE 64
#define EDITOR3D_MAX_SELECTED_FACES 64
#define EDITOR3D_MAX_SELECTED_EDGES 64
#define EDITOR3D_MAX_SELECTED_VERTICES 64
#define EDITOR3D_MAX_CLIPPED 80
/* How dark a material is shown on a face turned away from the light. */
#define EDITOR3D_TEXTURE_SHADE 0.55f
#define EDITOR3D_CLICK_RADIUS 8.0f
#define EDITOR3D_DRAG_THRESHOLD 4.0f
#define EDITOR3D_VERTEX_SNAP_PIXELS 14.0f
#define EDITOR3D_VERTEX_SNAP_DISTANCE 24.0f

typedef enum { EDIT_DRAG_NONE, EDIT_DRAG_PAN, EDIT_DRAG_CREATE, EDIT_DRAG_MOVE, EDIT_DRAG_RESIZE, EDIT_DRAG_FACE, EDIT_DRAG_VERTEX, EDIT_DRAG_EDGE, EDIT_DRAG_POINT, EDIT_DRAG_MARQUEE, EDIT_DRAG_GIZMO, EDIT_DRAG_NODE } editor_drag_t;
typedef enum { EDIT_SECTOR_VOLUME, EDIT_SECTOR_FACE, EDIT_SECTOR_VERTEX, EDIT_SECTOR_EDGE, EDIT_SECTOR_KNIFE } editor_sector_mode_t;
typedef enum { EDIT_ORTHO_TOP, EDIT_ORTHO_FRONT, EDIT_ORTHO_RIGHT } editor_ortho_view_t;
typedef struct { int sector, face; } editor_face_ref_t;
typedef struct { int sector, face, edge; } editor_edge_ref_t;
typedef struct { int sector, vertex; } editor_vertex_ref_t;
typedef struct
{
	qboolean valid, has_revision;
	int x, y, sector, face;
	float viewport[4];
	uint64_t revision;
	vec3_t camera;
	float yaw, pitch;
} editor_face_click_t;
static struct
{
	qboolean active, ctrl, shift, perspective;
	editor_ui_adapter_t api;
	vec3_t center;
	float zoom;
	editor_ortho_view_t ortho_view;
	int mouse_x, mouse_y, start_x, start_y;
	float anchor_x, anchor_y;
	editor_drag_t drag;
	int drag_index;
	editor_sector_mode_t sector_mode;
	int create_prop_type;
	int sector_face, sector_vertex, sector_edge, portal_sector, portal_face;
	/* The Face and Edge tools can collect several items; the singular fields
	 * are the primary one for actions that need exactly one. */
	editor_face_ref_t selected_faces[EDITOR3D_MAX_SELECTED_FACES];
	int selected_face_count;
	editor_edge_ref_t selected_edges[EDITOR3D_MAX_SELECTED_FACES];
	int selected_edge_count;
	editor_vertex_ref_t selected_vertices[EDITOR3D_MAX_SELECTED_VERTICES];
	int selected_vertex_count;
	vec3_t edge_origin, edge_delta;
	uint64_t portal_revision;
	vec3_t face_normal, vertex_origin, vertex_preview;
	vec3_t point_original, point_preview;
	uint64_t point_revision;
	qboolean vertex_snap, vertex_dragged;
	int vertex_snap_sector, vertex_snap_vertex;
	qboolean knife_pending, knife_preview_valid;
	int knife_sector, knife_face;
	uint64_t knife_revision;
	vec3_t knife_start, knife_preview;
	float face_distance;
	vec3_t original_mins, original_maxs, preview_mins, preview_maxs;
	vec3_t camera, drag_point, drag_normal;
	float yaw, pitch;
	qboolean move_forward, move_back, move_left, move_right, move_up, move_down;
	double last_update;
	char message[160];
	char message_session_status[256];
	double message_until;
	editor_face_click_t last_face_click, face_press;
	qboolean face_press_cycle, face_press_dragged;
	qboolean shortcut_dispatch; /* an action is running because its key was pressed */
	/* A move drag that carries the whole selection, and whether a press that
	 * does not turn into a drag should reduce the selection to the item pressed. */
	qboolean drag_group;
	editor_item_t pressed_item;
	/* A selection box adds to the selection when Ctrl was down at the press. */
	qboolean marquee_add;
	/* The Box tool: presses in the scene create instead of selecting. */
	qboolean box_tool;
	qboolean flat_faces; /* the 3D view shows faces in flat colours rather than with their materials */
	float grid;
	/* A press of the right button that has not moved opens the context menu
	 * on release; a command chosen there places things where it was opened. */
	qboolean place_override;
	int context_x, context_y, place_x, place_y;
	/* A drag of one of the move gizmo's arrows: the axis, where the gizmo
	 * stood, how far along the axis the pointer was at the press and was
	 * last found to be, and the snapped move so far. */
	int gizmo_axis;
	vec3_t gizmo_origin, gizmo_delta;
	float gizmo_start, gizmo_last;
} ui = {.grid = EDITOR_GRID_DEFAULT, .zoom = 1.0f, .drag_index = -1, .sector_face = -1, .sector_edge = -1, .sector_vertex = -1,
	.portal_sector = -1, .portal_face = -1, .perspective = true, .camera = {0, 0, 80}};

static void EditorUI_ClearEdgeSelection (void)
{
	ui.selected_edge_count = 0; ui.sector_edge = -1;
}
static void EditorUI_ClearFaceSelection (void)
{
	ui.selected_face_count = 0; ui.sector_face = -1;
	EditorUI_ClearEdgeSelection ();
}
static void EditorUI_ClearVertexSelection (void)
{
	ui.selected_vertex_count = 0; ui.sector_vertex = -1;
}
static int EditorUI_VertexIndex (int sector, int vertex)
{
	for (int i = 0; i < ui.selected_vertex_count; ++i)
		if (ui.selected_vertices[i].sector == sector && ui.selected_vertices[i].vertex == vertex) return i;
	return -1;
}
static qboolean EditorUI_VertexChosen (int sector, int vertex) { return EditorUI_VertexIndex (sector, vertex) >= 0; }
static void EditorUI_SetPrimaryVertex (int index)
{
	if (index < 0 || index >= ui.selected_vertex_count) { ui.sector_vertex = -1; return; }
	ui.sector_vertex = ui.selected_vertices[index].vertex;
	ui.drag_index = ui.selected_vertices[index].sector;
	ui.sector_face = -1;
	if (ui.api.select) ui.api.select (ui.api.context, ui.selected_vertices[index].sector);
}
static void EditorUI_AddVertex (int sector, int vertex)
{
	int existing = EditorUI_VertexIndex (sector, vertex);
	if (existing < 0)
	{
		if (ui.selected_vertex_count >= EDITOR3D_MAX_SELECTED_VERTICES) return;
		existing = ui.selected_vertex_count++;
		ui.selected_vertices[existing] = (editor_vertex_ref_t){sector, vertex};
	}
	EditorUI_SetPrimaryVertex (existing);
}
static void EditorUI_RemoveVertex (int sector, int vertex)
{
	int at = EditorUI_VertexIndex (sector, vertex);
	if (at < 0) return;
	memmove (&ui.selected_vertices[at], &ui.selected_vertices[at + 1], (size_t)(ui.selected_vertex_count - at - 1) * sizeof (*ui.selected_vertices));
	--ui.selected_vertex_count;
	EditorUI_SetPrimaryVertex (ui.selected_vertex_count - 1);
}
static void EditorUI_SelectVertexOnly (int sector, int vertex)
{ ui.selected_vertex_count = 0; EditorUI_AddVertex (sector, vertex); }
static void EditorUI_ToggleVertex (int sector, int vertex)
{
	if (EditorUI_VertexIndex (sector, vertex) >= 0) EditorUI_RemoveVertex (sector, vertex);
	else EditorUI_AddVertex (sector, vertex);
}
static int EditorUI_FaceIndex (int sector, int face)
{
	for (int i = 0; i < ui.selected_face_count; ++i)
		if (ui.selected_faces[i].sector == sector && ui.selected_faces[i].face == face) return i;
	return -1;
}
static qboolean EditorUI_FaceChosen (int sector, int face)
{ return EditorUI_FaceIndex (sector, face) >= 0; }
static void EditorUI_SetPrimaryFace (int index)
{
	if (index < 0 || index >= ui.selected_face_count) { ui.sector_face = -1; return; }
	ui.sector_face = ui.selected_faces[index].face;
	ui.drag_index = ui.selected_faces[index].sector;
	if (ui.api.select) ui.api.select (ui.api.context, ui.selected_faces[index].sector);
}
static void EditorUI_AddFace (int sector, int face)
{
	int existing = EditorUI_FaceIndex (sector, face);
	if (existing < 0)
	{
		if (ui.selected_face_count >= EDITOR3D_MAX_SELECTED_FACES) return;
		existing = ui.selected_face_count++;
		ui.selected_faces[existing] = (editor_face_ref_t){sector, face};
	}
	EditorUI_SetPrimaryFace (existing);
}
static void EditorUI_RemoveFace (int sector, int face)
{
	int at = EditorUI_FaceIndex (sector, face);
	if (at < 0) return;
	memmove (&ui.selected_faces[at], &ui.selected_faces[at + 1], (size_t)(ui.selected_face_count - at - 1) * sizeof (*ui.selected_faces));
	--ui.selected_face_count;
	EditorUI_SetPrimaryFace (ui.selected_face_count - 1);
}
static int EditorUI_EdgeIndex (int sector, int face, int edge)
{
	for (int i = 0; i < ui.selected_edge_count; ++i)
		if (ui.selected_edges[i].sector == sector && ui.selected_edges[i].face == face && ui.selected_edges[i].edge == edge) return i;
	return -1;
}
static void EditorUI_SetPrimaryEdge (int index)
{
	if (index < 0 || index >= ui.selected_edge_count) { ui.sector_edge = -1; return; }
	ui.sector_edge = ui.selected_edges[index].edge;
	ui.sector_face = ui.selected_edges[index].face;
	ui.drag_index = ui.selected_edges[index].sector;
	if (ui.api.select) ui.api.select (ui.api.context, ui.selected_edges[index].sector);
}
static void EditorUI_AddEdge (int sector, int face, int edge)
{
	int existing = EditorUI_EdgeIndex (sector, face, edge);
	if (existing < 0)
	{
		if (ui.selected_edge_count >= EDITOR3D_MAX_SELECTED_EDGES) return;
		existing = ui.selected_edge_count++;
		ui.selected_edges[existing] = (editor_edge_ref_t){sector, face, edge};
	}
	EditorUI_SetPrimaryEdge (existing);
}
static void EditorUI_RemoveEdge (int sector, int face, int edge)
{
	int at = EditorUI_EdgeIndex (sector, face, edge);
	if (at < 0) return;
	memmove (&ui.selected_edges[at], &ui.selected_edges[at + 1], (size_t)(ui.selected_edge_count - at - 1) * sizeof (*ui.selected_edges));
	--ui.selected_edge_count;
	EditorUI_SetPrimaryEdge (ui.selected_edge_count - 1);
}
static void EditorUI_SelectEdgeOnly (int sector, int face, int edge)
{ ui.selected_edge_count = 0; EditorUI_AddEdge (sector, face, edge); }
static void EditorUI_ToggleEdge (int sector, int face, int edge)
{
	if (EditorUI_EdgeIndex (sector, face, edge) >= 0) EditorUI_RemoveEdge (sector, face, edge);
	else EditorUI_AddEdge (sector, face, edge);
}
static void EditorUI_SelectFaceOnly (int sector, int face)
{ ui.selected_face_count = 0; EditorUI_AddFace (sector, face); }
static void EditorUI_ToggleFace (int sector, int face)
{
	if (EditorUI_FaceIndex (sector, face) >= 0) EditorUI_RemoveFace (sector, face);
	else EditorUI_AddFace (sector, face);
}
static void Editor3D_Update (int x, int y);
static qboolean Editor3D_KeyEvent (int key, qboolean down);
static qboolean Editor3D_ProjectEdge (const vec3_t start, const vec3_t end, float out[2][3]);
static int Editor3D_NearestEdge (int x, int y, int *sector_out, int *face_out, int *edge_out, vec3_t origin);
static void Editor3D_Draw (cb_context_t *cbx);
static int Editor3D_Clip2D (float input[][3], int count, float output[][3], int axis, float edge, qboolean greater);
static qboolean Editor3D_SameFaceClickView (const editor_face_click_t *click);
static void EditorUI_ClearPortalEdges (void);
static qboolean Editor3D_PlaceLight (void);
typedef enum { EDIT_PICK_NEAREST, EDIT_PICK_NEXT, EDIT_PICK_CURRENT, EDIT_PICK_OPAQUE } editor3d_pick_t;
static int Editor3D_Pick (float x, float y, vec3_t point, int *display_face, int *source_face, editor3d_pick_t mode);
static int Editor3D_PickPoint (int x, int y, vec3_t position);
static void Editor3D_Basis (vec3_t forward, vec3_t right, vec3_t up);
static float Editor3D_Focal (void);
static qboolean Editor3D_Ground (float x, float y, vec3_t point);
static void EditorUI_RegisterActions (void);
static editor_item_t EditorUI_ItemAt (int x, int y);
static qboolean Editor3D_ProjectPoint (const vec3_t point, float screen[3]);
static void Editor3D_Ray (float x, float y, vec3_t ray);
static int EditorUI_GizmoAxisAt (int px, int py);
static void EditorUI_ContextClick (void);
/* The item under an idle pointer is outlined in this colour, a light blue. */
#define EDITOR_HOVER_COLOR 244
/* Node markers: blue diamonds for the node document's free nodes (point
 * entities are gold squares), green with a centre dot if grabbable, white and
 * larger if selected. */
#define EDITOR_NODE_COLOR		   208
#define EDITOR_NODE_GRAB_COLOR	   63
#define EDITOR_NODE_SELECTED_COLOR 15
#define EDITOR_NODE_MARKERS_MAX	   256
static void EditorUI_SnapshotNodes (void);
static int	EditorUI_PickNode2D (float x, float y, const float *point);
static int	Editor3D_PickNode (int x, int y, const float *point);
static void EditorUI_PressNode (int index);
static void EditorUI_FinishNodeDrag (void);
static void EditorUI_DrawNodeMarkers (cb_context_t *cbx);
static void Editor3D_DrawNodeMarkers (cb_context_t *cbx);
static void Editor3D_Line (cb_context_t *cbx, const float a[3], const float b[3], int color);
/* How strongly a selected volume's faces are tinted yellow in the 3D view. */
#define EDITOR3D_SELECTION_TINT 0.35f

/* Interface sizes are authored for a 900-line window and scaled in quarter
 * steps for larger ones; EditorUI_SetScale overrides the automatic choice. */
static float ui_scale_override;
void EditorUI_SetScale (float scale) { ui_scale_override = isfinite (scale) && scale > 0 ? CLAMP (0.5f, scale, 8.0f) : 0; }
float EditorUI_Scale (void)
{
	if (ui_scale_override > 0) return ui_scale_override;
	return CLAMP (1.0f, floorf (glheight / 900.0f * 4.0f + 0.5f) * 0.25f, 4.0f);
}
/* x and y are pixels: the top-left corner of the line. */
static void EditorUI_Text (cb_context_t *cbx, float x, float y, const char *text);
/* The scene viewport: every projection, pick, clip and scene draw is relative
 * to this rectangle, in window pixels. The editor shell places it between its
 * bars and panels with EditorUI_SetViewport; otherwise it is the window. */
static qboolean ui_viewport_custom;
static float ui_viewport[4];
void EditorUI_SetViewport (const float *rect)
{
	ui_viewport_custom = rect && isfinite (rect[0]) && isfinite (rect[1]) && isfinite (rect[2]) && isfinite (rect[3]);
	if (ui_viewport_custom) memcpy (ui_viewport, rect, sizeof (ui_viewport));
}
static float EditorUI_Left (void) { return ui_viewport_custom ? CLAMP (0.0f, floorf (ui_viewport[0]), (float)glwidth) : 0.0f; }
static float EditorUI_Right (void)
{ return ui_viewport_custom ? CLAMP (EditorUI_Left (), floorf (ui_viewport[0] + ui_viewport[2]), (float)glwidth) : (float)glwidth; }
static float EditorUI_Top (void) { return ui_viewport_custom ? CLAMP (0.0f, floorf (ui_viewport[1]), (float)glheight) : 0.0f; }
static float EditorUI_Bottom (void)
{ return ui_viewport_custom ? CLAMP (EditorUI_Top (), floorf (ui_viewport[1] + ui_viewport[3]), (float)glheight) : (float)glheight; }
static float EditorUI_CenterX (void) { return (EditorUI_Left () + EditorUI_Right ()) * 0.5f; }
static float EditorUI_CenterY (void) { return (EditorUI_Top () + EditorUI_Bottom ()) * 0.5f; }
void EditorUI_GetViewport (float rect[4])
{
	rect[0] = EditorUI_Left (); rect[1] = EditorUI_Top ();
	rect[2] = EditorUI_Right () - rect[0]; rect[3] = EditorUI_Bottom () - rect[1];
}
/* Scene labels are clipped to the viewport, so they stay off the shell's panels. */
static void EditorUI_Text (cb_context_t *cbx, float x, float y, const char *text)
{
	float clip[4]; EditorUI_GetViewport (clip);
	Draw_UIText (cbx, x, y, EDITOR_TEXT_EM * EditorUI_Scale (), text, clip, 1, 1, 1, 1);
}
static float EditorUI_Snap (float value) { return floorf (value / ui.grid + 0.5f) * ui.grid; }
static qboolean EditorUI_SectorMode (void) { return ui.api.sector_mode && ui.api.sector_mode (ui.api.context); }
static int EditorUI_HAxis (void) { return ui.ortho_view == EDIT_ORTHO_RIGHT ? 1 : 0; }
static int EditorUI_VAxis (void) { return ui.ortho_view == EDIT_ORTHO_TOP ? 1 : 2; }
static int EditorUI_DepthAxis (void) { return ui.ortho_view == EDIT_ORTHO_TOP ? 2 : ui.ortho_view == EDIT_ORTHO_FRONT ? 1 : 0; }
static const char *EditorUI_AxisName (int axis) { return axis == 0 ? "X" : axis == 1 ? "Y" : "Z"; }
/* Use the document's exact positions when available: unrelated vertices can
 * round to the same float in the viewport at large world coordinates. */
static qboolean EditorUI_VertexMovesWithDrag (int sector, int vertex)
{
	if (ui.drag != EDIT_DRAG_VERTEX) return false;
	if (ui.api.sector_vertex_coincident)
		return ui.api.sector_vertex_coincident (ui.api.context, sector, vertex, ui.drag_index, ui.sector_vertex);
	return sector == ui.drag_index && vertex == ui.sector_vertex;
}
static qboolean EditorUI_FaceVertexMovesWithDrag (int sector, int face, int corner, qboolean display_polygon, const vec3_t position)
{
	if (ui.drag != EDIT_DRAG_VERTEX) return false;
	if (ui.api.sector_face_vertex_coincident)
		return ui.api.sector_face_vertex_coincident (ui.api.context, sector, face, corner,
			ui.drag_index, ui.sector_vertex, display_polygon);
	vec3_t diff; VectorSubtract (position, ui.vertex_origin, diff);
	return sector == ui.drag_index && DotProduct (diff, diff) < 0.0001f;
}
static void EditorUI_ClearPendingPortal (void) { ui.portal_sector = ui.portal_face = -1; }
static void EditorUI_ResetFaceCycle (void)
{
	ui.last_face_click.valid = ui.face_press.valid = false;
	ui.face_press_cycle = ui.face_press_dragged = false;
}
editor_ui_view_t EditorUI_GetView (void)
{
	return ui.perspective ? EDITOR_VIEW_PERSPECTIVE : (editor_ui_view_t)(EDITOR_VIEW_TOP + ui.ortho_view);
}
void EditorUI_SetView (editor_ui_view_t view)
{
	if (view < EDITOR_VIEW_PERSPECTIVE || view > EDITOR_VIEW_RIGHT) return;
	ui.knife_pending = ui.knife_preview_valid = false;
	EditorUI_ResetFaceCycle (); EditorUI_ClearPendingPortal ();
	ui.perspective = view == EDITOR_VIEW_PERSPECTIVE;
	if (!ui.perspective) ui.ortho_view = (editor_ortho_view_t)(view - EDITOR_VIEW_TOP);
	ui.drag = EDIT_DRAG_NONE; ui.vertex_snap = false;
	EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
	ui.move_forward = ui.move_back = ui.move_left = ui.move_right = ui.move_up = ui.move_down = false;
	ui.last_update = 0;
}

void EditorUI_ScreenToWorld (float x, float y, float *world_x, float *world_y)
{
	if (world_x) *world_x = ui.center[EditorUI_HAxis ()] + (x - EditorUI_CenterX ()) / ui.zoom;
	if (world_y) *world_y = ui.center[EditorUI_VAxis ()] + (EditorUI_CenterY () - y) / ui.zoom;
}
void EditorUI_WorldToScreen (float x, float y, float *screen_x, float *screen_y)
{
	if (screen_x) *screen_x = EditorUI_CenterX () + (x - ui.center[EditorUI_HAxis ()]) * ui.zoom;
	if (screen_y) *screen_y = EditorUI_CenterY () - (y - ui.center[EditorUI_VAxis ()]) * ui.zoom;
}
void EditorUI_SetAdapter (const editor_ui_adapter_t *adapter)
{
	EditorUI_ClearPortalEdges ();
	ui.knife_pending = ui.knife_preview_valid = false;
	ui.api = adapter ? *adapter : (editor_ui_adapter_t){0};
	if (adapter) EditorUI_RegisterActions ();
	ui.drag = EDIT_DRAG_NONE;
	ui.vertex_snap = false;
	ui.sector_mode = EDIT_SECTOR_VOLUME;
	ui.create_prop_type = 0;
	EditorUI_ClearFaceSelection (); ui.portal_sector = ui.portal_face = -1; EditorUI_ClearVertexSelection ();
	EditorUI_ResetFaceCycle ();
}
const editor_ui_adapter_t *EditorUI_Adapter (void) { return &ui.api; }
void EditorUI_Focus (const vec3_t origin)
{
	ui.knife_pending = ui.knife_preview_valid = false;
	ui.vertex_snap = false;
	ui.camera[0] = origin[0]; ui.camera[1] = origin[1]; ui.camera[2] = origin[2] + 48;
	VectorCopy (origin, ui.center);
	ui.yaw = ui.pitch = 0;
	ui.sector_mode = EDIT_SECTOR_VOLUME; ui.box_tool = false;
	EditorUI_ClearFaceSelection (); ui.portal_sector = ui.portal_face = -1; EditorUI_ClearVertexSelection ();
	EditorUI_ResetFaceCycle ();
}
void EditorUI_SetActive (qboolean active)
{
	if (!active) EditorUI_ClearPortalEdges ();
	EditorControls_SetActive (active);
	ui.knife_pending = ui.knife_preview_valid = false;
	ui.active = active;
	ui.ctrl = ui.shift = false;
	ui.drag = EDIT_DRAG_NONE;
	ui.vertex_snap = false;
	ui.move_forward = ui.move_back = ui.move_left = ui.move_right = ui.move_up = ui.move_down = false;
	ui.last_update = 0;
	ui.message[0] = 0;
	EditorUI_ResetFaceCycle ();
}
qboolean EditorUI_IsActive (void) { return ui.active; }
void EditorUI_CancelDrag (void)
{
	EditorControls_CancelInput ();
	ui.knife_pending = ui.knife_preview_valid = false;
	ui.drag = EDIT_DRAG_NONE; ui.ctrl = ui.shift = false;
	ui.vertex_snap = false;
	ui.move_forward = ui.move_back = ui.move_left = ui.move_right = ui.move_up = ui.move_down = false;
	ui.last_update = 0;
	EditorUI_ResetFaceCycle ();
}
qboolean EditorUI_CancelKnife (void)
{
	if (!ui.active || !ui.perspective || ui.sector_mode != EDIT_SECTOR_KNIFE || !ui.knife_pending) return false;
	ui.knife_pending = ui.knife_preview_valid = false;
	EditorUI_SetStatus ("Knife cut cancelled");
	return true;
}
/* Escape: give up whatever is being dragged, leaving the document and the
 * selection as they were, or else an unfinished knife cut. Panning and
 * looking around are not things to cancel. */
qboolean EditorUI_CancelGesture (void)
{
	if (ui.active && ui.drag != EDIT_DRAG_NONE && ui.drag != EDIT_DRAG_PAN)
	{
		ui.drag = EDIT_DRAG_NONE; ui.drag_group = false; ui.vertex_snap = false;
		EditorUI_SetStatus ("Drag cancelled");
		return true;
	}
	return EditorUI_CancelKnife ();
}
static const char *EditorUI_SessionStatus (void)
{
	const char *status = ui.api.status ? ui.api.status (ui.api.context) : NULL;
	return status ? status : "";
}
void EditorUI_SetStatus (const char *message)
{
	q_strlcpy (ui.message, message ? message : "", sizeof (ui.message));
	q_strlcpy (ui.message_session_status, EditorUI_SessionStatus (), sizeof (ui.message_session_status));
	ui.message_until = realtime + 5.0;
}
static const char *EditorUI_StatusText (void)
{
	const char *session = EditorUI_SessionStatus ();
	if (*ui.message && realtime < ui.message_until && !strcmp (session, ui.message_session_status)) return ui.message;
	return session;
}
static void EditorUI_FallbackError (const char *old_status, const char *message)
{
	/* An adapter may have provided a more specific validation error. */
	if (!strcmp (old_status, EditorUI_SessionStatus ())) EditorUI_SetStatus (message);
	else ui.message[0] = 0;
}

static qboolean EditorUI_InViewport (int x, int y)
{
	return x >= EditorUI_Left () && x < EditorUI_Right () && y >= EditorUI_Top () && y < EditorUI_Bottom ();
}
static int EditorUI_Selected (void) { return ui.api.selected ? ui.api.selected (ui.api.context) : -1; }
static int EditorUI_PointSelected (void) { return ui.api.point_selected ? ui.api.point_selected (ui.api.context) : -1; }
/* ---- Selection ----
 * With the adapter's set callbacks several items can be selected; without
 * them there is at most the one that select and point_select chose. */
static qboolean EditorUI_MultiSelect (void) { return ui.api.selection_count && ui.api.selection_item && ui.api.selection_set; }
static int EditorUI_SelectionCount (void)
{
	if (EditorUI_MultiSelect ()) return ui.api.selection_count (ui.api.context);
	return EditorUI_Selected () >= 0 || EditorUI_PointSelected () >= 0;
}
static qboolean EditorUI_ItemSelected (editor_item_t item)
{
	if (item.index < 0) return false;
	if (!EditorUI_MultiSelect ()) return item.index == (item.kind == EDITOR_ITEM_POINT ? EditorUI_PointSelected () : EditorUI_Selected ());
	editor_item_t other;
	for (int i = ui.api.selection_count (ui.api.context) - 1; i >= 0; --i)
		if (ui.api.selection_item (ui.api.context, i, &other) && other.kind == item.kind && other.index == item.index) return true;
	return false;
}
static void EditorUI_SelectOnly (editor_item_t item)
{
	if (item.kind == EDITOR_ITEM_POINT) { if (ui.api.point_select) ui.api.point_select (ui.api.context, item.index); }
	else if (ui.api.select) ui.api.select (ui.api.context, item.index);
}
/* Read the whole selection, change it, and write it back. */
static editor_selection_t ui_selection_scratch;
static void EditorUI_LoadSelection (void)
{
	editor_item_t item;
	EditorSelection_Clear (&ui_selection_scratch);
	for (int i = 0, n = ui.api.selection_count (ui.api.context); i < n; ++i)
		if (ui.api.selection_item (ui.api.context, i, &item)) EditorSelection_Add (&ui_selection_scratch, item);
}
static void EditorUI_StoreSelection (void)
{
	ui.api.selection_set (ui.api.context, ui_selection_scratch.items, ui_selection_scratch.count);
}
/* A press on an item. Ctrl toggles it, and no drag follows. Otherwise an
 * item that is part of a larger selection keeps that selection, so that a
 * drag moves all of it and a plain click reduces to the item on release; any
 * other item becomes the whole selection. Returns true for a toggle. */
static qboolean EditorUI_PressItem (editor_item_t item)
{
	ui.drag_group = false; ui.pressed_item = item;
	if (!EditorUI_MultiSelect ()) { EditorUI_SelectOnly (item); return false; }
	if (ui.ctrl)
	{
		EditorUI_LoadSelection (); EditorSelection_Toggle (&ui_selection_scratch, item); EditorUI_StoreSelection ();
		return true;
	}
	if (EditorUI_SelectionCount () > 1 && EditorUI_ItemSelected (item))
	{
		EditorUI_LoadSelection (); EditorSelection_Add (&ui_selection_scratch, item); EditorUI_StoreSelection (); /* now primary */
		ui.drag_group = true;
		return false;
	}
	EditorUI_SelectOnly (item);
	return false;
}
/* While something is being dragged to a new place: how far it has moved. */
static qboolean EditorUI_MoveDelta (vec3_t delta)
{
	if (ui.drag == EDIT_DRAG_GIZMO) VectorCopy (ui.gizmo_delta, delta);
	else if (ui.drag == EDIT_DRAG_MOVE) VectorSubtract (ui.preview_mins, ui.original_mins, delta);
	else if (ui.drag == EDIT_DRAG_POINT) VectorSubtract (ui.point_preview, ui.point_original, delta);
	else return false;
	return true;
}
/* What the frame being drawn shows as selected, gathered once at the start
 * of the draw so that each item is a lookup. */
static qboolean EditorUI_GatherMarquee (void);
static struct { qboolean *volumes, *points; int volume_count, point_count, count; editor_item_t hover; } ui_shown;
static void EditorUI_RefreshShownSelection (void)
{
	const int volumes = ui.api.brush_count ? ui.api.brush_count (ui.api.context) : 0;
	const int points = ui.api.point_count ? ui.api.point_count (ui.api.context) : 0;
	if (volumes != ui_shown.volume_count)
	{ free (ui_shown.volumes); ui_shown.volumes = volumes > 0 ? calloc ((size_t)volumes, sizeof (qboolean)) : NULL; ui_shown.volume_count = ui_shown.volumes ? volumes : 0; }
	if (points != ui_shown.point_count)
	{ free (ui_shown.points); ui_shown.points = points > 0 ? calloc ((size_t)points, sizeof (qboolean)) : NULL; ui_shown.point_count = ui_shown.points ? points : 0; }
	if (ui_shown.volumes) memset (ui_shown.volumes, 0, (size_t)ui_shown.volume_count * sizeof (qboolean));
	if (ui_shown.points) memset (ui_shown.points, 0, (size_t)ui_shown.point_count * sizeof (qboolean));
	ui_shown.count = EditorUI_SelectionCount ();
	/* With nothing being dragged, the Select tool shows what a click would pick. */
	ui_shown.hover = (editor_item_t){EDITOR_ITEM_VOLUME, -1};
	if (ui.drag == EDIT_DRAG_NONE && EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VOLUME && !ui.box_tool && !EditorControls_PointerBusy () &&
		EditorUI_GizmoAxisAt (ui.mouse_x, ui.mouse_y) < 0)
		ui_shown.hover = EditorUI_ItemAt (ui.mouse_x, ui.mouse_y);
	if (!EditorUI_MultiSelect ())
	{
		const int volume = EditorUI_Selected (), point = EditorUI_PointSelected ();
		if (volume >= 0 && volume < ui_shown.volume_count) ui_shown.volumes[volume] = true;
		if (point >= 0 && point < ui_shown.point_count) ui_shown.points[point] = true;
		return;
	}
	/* A selection box being dragged shows what it would select. */
	const qboolean preview = EditorUI_GatherMarquee ();
	if (preview) ui_shown.count = ui_selection_scratch.count;
	editor_item_t item;
	for (int i = 0; i < ui_shown.count; ++i)
	{
		if (preview) item = ui_selection_scratch.items[i];
		else if (!ui.api.selection_item (ui.api.context, i, &item)) continue;
		if (item.index < 0) continue;
		if (item.kind == EDITOR_ITEM_VOLUME && item.index < ui_shown.volume_count) ui_shown.volumes[item.index] = true;
		if (item.kind == EDITOR_ITEM_POINT && item.index < ui_shown.point_count) ui_shown.points[item.index] = true;
	}
}
static qboolean EditorUI_ShownSelected (editor_item_kind_t kind, int index)
{
	if (index < 0) return false;
	return kind == EDITOR_ITEM_POINT ? index < ui_shown.point_count && ui_shown.points[index] : index < ui_shown.volume_count && ui_shown.volumes[index];
}
static qboolean EditorUI_Hovered (editor_item_kind_t kind, int index)
{ return index >= 0 && ui_shown.hover.index == index && ui_shown.hover.kind == kind; }
/* Whether a drawn item follows the drag in progress: the one grabbed, and
 * with it the rest of the selection when the drag carries the group. */
static qboolean EditorUI_MovesWithDrag (editor_item_kind_t kind, int index)
{
	/* In a face, edge or vertex tool the arrow carries only that topology;
	 * EditorUI_GizmoMovesVertex previews it on the face vertices. */
	if (ui.drag == EDIT_DRAG_GIZMO) return ui.sector_mode == EDIT_SECTOR_VOLUME && EditorUI_ShownSelected (kind, index);
	if (ui.drag != EDIT_DRAG_MOVE && ui.drag != EDIT_DRAG_POINT) return false;
	if (index == ui.drag_index && kind == (ui.drag == EDIT_DRAG_POINT ? EDITOR_ITEM_POINT : EDITOR_ITEM_VOLUME)) return true;
	return ui.drag_group && EditorUI_ShownSelected (kind, index);
}
/* Whether the move gizmo's pending delta applies to this face vertex. The
 * face, edge and vertex tools have their own selection, not the volume's. */
static qboolean EditorUI_GizmoMovesVertex (int sector, int source, const vec3_t position)
{
	if (ui.drag != EDIT_DRAG_GIZMO || ui.sector_mode == EDIT_SECTOR_VOLUME) return false;
	if (ui.sector_mode == EDIT_SECTOR_FACE) return EditorUI_FaceChosen (sector, source);
	if (ui.sector_mode == EDIT_SECTOR_VERTEX)
	{
		if (sector != ui.drag_index || ui.sector_vertex < 0) return false;
		vec3_t delta;
		VectorSubtract (position, ui.vertex_origin, delta);
		return DotProduct (delta, delta) < 0.0001f;
	}
	if (ui.sector_mode != EDIT_SECTOR_EDGE || !ui.api.sector_source_face_vertices) return false;
	int n = ui.api.sector_source_face_vertices (ui.api.context, sector, source, NULL, 0);
	vec3_t verts[EDITOR3D_MAX_FACE];
	if (n < 3 || n > EDITOR3D_MAX_FACE || ui.api.sector_source_face_vertices (ui.api.context, sector, source, verts, n) != n) return false;
	for (int i = 0; i < ui.selected_edge_count; ++i)
	{
		const editor_edge_ref_t *edge = &ui.selected_edges[i];
		if (edge->sector != sector || edge->face != source || edge->edge < 0 || edge->edge >= n) continue;
		for (int e = 0; e < 2; ++e)
		{
			vec3_t delta;
			VectorSubtract (position, verts[(edge->edge + e) % n], delta);
			if (DotProduct (delta, delta) < 0.0001f) return true;
		}
	}
	return false;
}
/* Move everything selected as one step. */
static void EditorUI_TranslateSelection (const vec3_t delta)
{
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	if (ui.sector_mode == EDIT_SECTOR_FACE && ui.selected_face_count > 0 && ui.api.sector_move_faces)
	{
		int sectors[EDITOR3D_MAX_SELECTED_FACES], faces[EDITOR3D_MAX_SELECTED_FACES];
		for (int i = 0; i < ui.selected_face_count; ++i) { sectors[i] = ui.selected_faces[i].sector; faces[i] = ui.selected_faces[i].face; }
		if (ui.api.sector_move_faces (ui.api.context, sectors, faces, ui.selected_face_count, delta)) return;
	}
	else if (ui.sector_mode == EDIT_SECTOR_EDGE && ui.selected_edge_count > 0 && ui.api.sector_move_edges)
	{
		int sectors[EDITOR3D_MAX_SELECTED_EDGES], faces[EDITOR3D_MAX_SELECTED_EDGES], edges[EDITOR3D_MAX_SELECTED_EDGES];
		for (int i = 0; i < ui.selected_edge_count; ++i)
		{ sectors[i] = ui.selected_edges[i].sector; faces[i] = ui.selected_edges[i].face; edges[i] = ui.selected_edges[i].edge; }
		if (ui.api.sector_move_edges (ui.api.context, sectors, faces, edges, ui.selected_edge_count, delta)) return;
	}
	else if (ui.sector_mode == EDIT_SECTOR_VERTEX && ui.sector_vertex >= 0 && ui.api.sector_vertex && ui.api.sector_set_vertex)
	{
		vec3_t position, moved;
		if (ui.api.sector_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, position))
		{
			VectorAdd (position, delta, moved);
			if (ui.api.sector_set_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, moved)) return;
		}
	}
	else if (ui.api.selection_translate && ui.api.selection_translate (ui.api.context, delta)) return;
	EditorUI_FallbackError (old_status, "Move rejected; it must preserve valid sectors and portals");
}
/* Finish a drag that carried the whole selection: move it all as one step,
 * or, if the pointer never moved it, treat the press as a click on one item. */
static qboolean EditorUI_FinishGroupMove (void)
{
	vec3_t delta;
	if (!ui.drag_group || !EditorUI_MoveDelta (delta)) return false;
	ui.drag_group = false;
	if (delta[0] || delta[1] || delta[2]) EditorUI_TranslateSelection (delta);
	else EditorUI_SelectOnly (ui.pressed_item);
	return true;
}
/* The face, vertex and knife tools work on one sector. */
static void EditorUI_ReduceToPrimary (void)
{
	editor_item_t primary;
	const int count = EditorUI_MultiSelect () ? ui.api.selection_count (ui.api.context) : 0;
	if (count > 1 && ui.api.selection_item (ui.api.context, count - 1, &primary)) ui.api.selection_set (ui.api.context, &primary, 1);
}
/* ---- Selection box ----
 * In an orthographic view of a sector document, dragging from empty space
 * draws a box. Dragged to the right it takes what it encloses, and dragged
 * to the left whatever it touches. Depth along the view axis is ignored. */
static qboolean EditorUI_BoxToolActive (void) { return ui.box_tool && EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VOLUME; }
/* A press that draws a new volume rather than choosing something. */
static qboolean EditorUI_Creating (void) { return ui.shift || EditorUI_BoxToolActive (); }
static qboolean EditorUI_CanMarquee (void) { return EditorUI_MultiSelect () && EditorUI_SectorMode (); }
static qboolean EditorUI_Marquee (float mins[2], float maxs[2], qboolean *touching)
{
	if (ui.drag != EDIT_DRAG_MARQUEE) return false;
	const float mx = ui.mouse_x - ui.start_x, my = ui.mouse_y - ui.start_y;
	if (mx * mx + my * my <= EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD) return false;
	float x, y; EditorUI_ScreenToWorld ((float)ui.mouse_x, (float)ui.mouse_y, &x, &y);
	mins[0] = q_min (ui.anchor_x, x); maxs[0] = q_max (ui.anchor_x, x);
	mins[1] = q_min (ui.anchor_y, y); maxs[1] = q_max (ui.anchor_y, y);
	*touching = ui.mouse_x < ui.start_x;
	return true;
}
static qboolean EditorUI_MarqueeTakes (editor_item_t item, const float mins[2], const float maxs[2], qboolean touching)
{
	const int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	vec3_t lo, hi;
	if (item.kind == EDITOR_ITEM_POINT)
	{
		if (!ui.api.point_origin || !ui.api.point_origin (ui.api.context, item.index, lo)) return false;
		return lo[h] >= mins[0] && lo[h] <= maxs[0] && lo[v] >= mins[1] && lo[v] <= maxs[1];
	}
	if (!ui.api.brush_bounds || !ui.api.brush_bounds (ui.api.context, item.index, lo, hi)) return false;
	if (touching) return hi[h] > mins[0] && lo[h] < maxs[0] && hi[v] > mins[1] && lo[v] < maxs[1];
	return lo[h] >= mins[0] && hi[h] <= maxs[0] && lo[v] >= mins[1] && hi[v] <= maxs[1];
}
/* What the box would select if released now, into the scratch selection. */
static qboolean EditorUI_GatherMarquee (void)
{
	float mins[2], maxs[2]; qboolean touching;
	if (!EditorUI_Marquee (mins, maxs, &touching)) return false;
	if (ui.marquee_add) EditorUI_LoadSelection (); else EditorSelection_Clear (&ui_selection_scratch);
	const int volumes = ui.api.brush_count ? ui.api.brush_count (ui.api.context) : 0;
	const int points = ui.api.point_count ? ui.api.point_count (ui.api.context) : 0;
	for (int kind = 0; kind < 2; ++kind)
		for (int i = 0, n = kind ? points : volumes; i < n; ++i)
		{
			const editor_item_t item = {kind ? EDITOR_ITEM_POINT : EDITOR_ITEM_VOLUME, i};
			if (EditorUI_MarqueeTakes (item, mins, maxs, touching)) EditorSelection_Add (&ui_selection_scratch, item);
		}
	return true;
}
static void EditorUI_FinishMarquee (void)
{
	if (!EditorUI_GatherMarquee ())
	{
		/* A click on nothing selects nothing, unless it was adding. */
		if (!ui.marquee_add && ui.api.select) ui.api.select (ui.api.context, -1);
		return;
	}
	EditorUI_StoreSelection ();
	const int count = EditorUI_SelectionCount ();
	char message[64]; q_snprintf (message, sizeof (message), "Selected %d item%s", count, count == 1 ? "" : "s");
	if (count) EditorUI_SetStatus (message);
}
/* ---- Move gizmo ----
 * With the Select tool and something selected, three arrows stand at the
 * middle of the selection, one along each world axis that the view shows.
 * Dragging an arrow moves the selection along that axis alone, a grid step
 * at a time. */
#define EDITOR_GIZMO_LENGTH 56.0f /* interface units */
#define EDITOR_GIZMO_PICK 7.0f
typedef struct
{
	vec3_t origin;
	float base[2], tip[3][2]; /* screen pixels */
	qboolean shown[3];
} editor_gizmo_t;
static qboolean EditorUI_SelectionCentre (vec3_t centre)
{
	vec3_t lo = {FLT_MAX, FLT_MAX, FLT_MAX}, hi = {-FLT_MAX, -FLT_MAX, -FLT_MAX}, a, b; editor_item_t item; qboolean any = false;
	if (!EditorUI_MultiSelect ()) return false;
	for (int i = 0, n = ui.api.selection_count (ui.api.context); i < n; ++i)
	{
		if (!ui.api.selection_item (ui.api.context, i, &item)) continue;
		if (item.kind == EDITOR_ITEM_POINT) { if (!ui.api.point_origin || !ui.api.point_origin (ui.api.context, item.index, a)) continue; VectorCopy (a, b); }
		else if (!ui.api.brush_bounds || !ui.api.brush_bounds (ui.api.context, item.index, a, b)) continue;
		for (int k = 0; k < 3; ++k) { lo[k] = q_min (lo[k], a[k]); hi[k] = q_max (hi[k], b[k]); }
		any = true;
	}
	for (int k = 0; k < 3; ++k) centre[k] = (lo[k] + hi[k]) * 0.5f;
	return any;
}
/* Where the move gizmo stands for whichever tool has a selection. */
static qboolean EditorUI_GizmoCentre (vec3_t centre)
{
	vec3_t lo = {FLT_MAX, FLT_MAX, FLT_MAX}, hi = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
	qboolean any = false;
	if (ui.sector_mode == EDIT_SECTOR_VOLUME) return EditorUI_SelectionCentre (centre);
	if (ui.sector_mode == EDIT_SECTOR_VERTEX)
		return ui.sector_vertex >= 0 && ui.api.sector_vertex && ui.api.sector_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, centre);
	if ((ui.sector_mode == EDIT_SECTOR_FACE || ui.sector_mode == EDIT_SECTOR_EDGE) && ui.api.sector_source_face_vertices)
	{
		if (ui.sector_mode == EDIT_SECTOR_FACE)
		{
			for (int i = 0; i < ui.selected_face_count; ++i)
			{
				const int sector = ui.selected_faces[i].sector, face = ui.selected_faces[i].face;
				int n = ui.api.sector_source_face_vertices (ui.api.context, sector, face, NULL, 0);
				vec3_t verts[EDITOR3D_MAX_FACE];
				if (n < 3 || n > EDITOR3D_MAX_FACE || ui.api.sector_source_face_vertices (ui.api.context, sector, face, verts, n) != n) continue;
				for (int v = 0; v < n; ++v) for (int k = 0; k < 3; ++k) { lo[k] = q_min (lo[k], verts[v][k]); hi[k] = q_max (hi[k], verts[v][k]); }
				any = true;
			}
		}
		else
		{
			for (int i = 0; i < ui.selected_edge_count; ++i)
			{
				const int sector = ui.selected_edges[i].sector, face = ui.selected_edges[i].face, edge = ui.selected_edges[i].edge;
				int n = ui.api.sector_source_face_vertices (ui.api.context, sector, face, NULL, 0);
				vec3_t verts[EDITOR3D_MAX_FACE];
				if (n < 3 || n > EDITOR3D_MAX_FACE || edge < 0 || edge >= n ||
					ui.api.sector_source_face_vertices (ui.api.context, sector, face, verts, n) != n) continue;
				for (int e = 0; e < 2; ++e) for (int k = 0; k < 3; ++k) { lo[k] = q_min (lo[k], verts[(edge + e) % n][k]); hi[k] = q_max (hi[k], verts[(edge + e) % n][k]); }
				any = true;
			}
		}
	}
	if (!any) return false;
	for (int k = 0; k < 3; ++k) centre[k] = (lo[k] + hi[k]) * 0.5f;
	return true;
}
static qboolean EditorUI_Gizmo (editor_gizmo_t *g)
{
	if (!EditorUI_SectorMode () || ui.box_tool) return false;
	if (ui.sector_mode == EDIT_SECTOR_VOLUME && !ui.api.selection_translate) return false;
	if (ui.sector_mode == EDIT_SECTOR_FACE && (!ui.selected_face_count || !ui.api.sector_move_faces)) return false;
	if (ui.sector_mode == EDIT_SECTOR_EDGE && (!ui.selected_edge_count || !ui.api.sector_move_edges)) return false;
	if (ui.sector_mode == EDIT_SECTOR_VERTEX && (ui.sector_vertex < 0 || !ui.api.sector_set_vertex)) return false;
	if (ui.sector_mode == EDIT_SECTOR_KNIFE) return false;
	if (ui.drag == EDIT_DRAG_GIZMO) VectorAdd (ui.gizmo_origin, ui.gizmo_delta, g->origin);
	else if (ui.drag != EDIT_DRAG_NONE || !EditorUI_GizmoCentre (g->origin)) return false;
	const float length = EDITOR_GIZMO_LENGTH * EditorUI_Scale ();
	if (!ui.perspective)
	{
		const int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
		EditorUI_WorldToScreen (g->origin[h], g->origin[v], &g->base[0], &g->base[1]);
		for (int axis = 0; axis < 3; ++axis)
		{
			g->shown[axis] = axis == h || axis == v;
			g->tip[axis][0] = g->base[0] + (axis == h ? length : 0); g->tip[axis][1] = g->base[1] - (axis == v ? length : 0);
		}
		return true;
	}
	float base[3]; qboolean any = false;
	if (!Editor3D_ProjectPoint (g->origin, base)) return false;
	g->base[0] = base[0]; g->base[1] = base[1];
	/* A short step along each axis shows which way it runs on screen. An axis
	 * that points nearly at the camera has no direction worth dragging. */
	const float step = 16, full = step * Editor3D_Focal () * base[2]; /* base[2] is the near distance, one unit, over the depth */
	for (int axis = 0; axis < 3; ++axis)
	{
		vec3_t end; float screen[3], sign = 1;
		VectorCopy (g->origin, end); end[axis] += step;
		if (!Editor3D_ProjectPoint (end, screen))
		{
			end[axis] = g->origin[axis] - step; sign = -1;
			if (!Editor3D_ProjectPoint (end, screen)) { g->shown[axis] = false; continue; }
		}
		const float dx = (screen[0] - base[0]) * sign, dy = (screen[1] - base[1]) * sign, across = sqrtf (dx * dx + dy * dy);
		g->shown[axis] = across > 0.2f * full;
		if (!g->shown[axis]) continue;
		g->tip[axis][0] = base[0] + dx / across * length; g->tip[axis][1] = base[1] + dy / across * length; any = true;
	}
	return any;
}
/* Which arrow is under a place on screen, or -1. The quarter nearest the
 * middle is left to whatever is selected there. */
static int EditorUI_GizmoAxisAt (int px, int py)
{
	editor_gizmo_t g; int best = -1; float nearest = EDITOR_GIZMO_PICK * EditorUI_Scale ();
	if (!EditorUI_Gizmo (&g)) return -1;
	for (int axis = 0; axis < 3; ++axis)
	{
		if (!g.shown[axis]) continue;
		const float ax = g.base[0] + (g.tip[axis][0] - g.base[0]) * 0.25f, ay = g.base[1] + (g.tip[axis][1] - g.base[1]) * 0.25f;
		const float bx = g.tip[axis][0] - ax, by = g.tip[axis][1] - ay, along = ((px - ax) * bx + (py - ay) * by) / (bx * bx + by * by);
		const float t = CLAMP (0.0f, along, 1.0f), dx = px - (ax + bx * t), dy = py - (ay + by * t), distance = sqrtf (dx * dx + dy * dy);
		if (distance < nearest) { nearest = distance; best = axis; }
	}
	return best;
}
/* How far along the dragged arrow's axis the pointer is: in a 2D view its
 * world coordinate, in 3D the point of the axis nearest the pointer's ray. */
static float EditorUI_GizmoParameter (void)
{
	if (!ui.perspective)
	{
		float x, y; EditorUI_ScreenToWorld ((float)ui.mouse_x, (float)ui.mouse_y, &x, &y);
		return ui.gizmo_axis == EditorUI_HAxis () ? x : y;
	}
	vec3_t ray, offset; Editor3D_Ray ((float)ui.mouse_x, (float)ui.mouse_y, ray);
	VectorSubtract (ui.gizmo_origin, ui.camera, offset);
	const float b = ray[ui.gizmo_axis], c = DotProduct (ray, ray), d = offset[ui.gizmo_axis], e = DotProduct (ray, offset), spread = c - b * b;
	if (spread > 1e-4f * c) ui.gizmo_last = (b * e - c * d) / spread; /* else the ray runs along the axis: keep the last answer */
	return ui.gizmo_last;
}
static void EditorUI_BeginGizmo (int axis)
{
	editor_gizmo_t g;
	if (!EditorUI_Gizmo (&g)) return;
	ui.gizmo_axis = axis; VectorCopy (g.origin, ui.gizmo_origin); ui.gizmo_delta[0] = ui.gizmo_delta[1] = ui.gizmo_delta[2] = 0;
	ui.gizmo_last = 0; ui.gizmo_start = EditorUI_GizmoParameter ();
	ui.drag = EDIT_DRAG_GIZMO; ui.drag_group = false;
	EditorUI_ClearPendingPortal ();
	/* A face, edge or vertex selection is what this gizmo moves. */
	if (ui.sector_mode == EDIT_SECTOR_VOLUME) { EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection (); }
}
static void EditorUI_UpdateGizmo (void)
{
	ui.gizmo_delta[ui.gizmo_axis] = floorf ((EditorUI_GizmoParameter () - ui.gizmo_start) / ui.grid + 0.5f) * ui.grid;
}
static void EditorUI_FinishGizmo (void)
{
	if (ui.gizmo_delta[0] || ui.gizmo_delta[1] || ui.gizmo_delta[2]) EditorUI_TranslateSelection (ui.gizmo_delta);
}
/* A screen-space quadrilateral in front of everything, trimmed to the scene. */
static void EditorUI_DrawOverlayQuad (cb_context_t *cbx, const float corners[4][2], const float rgba[4])
{
	float a[EDITOR3D_MAX_CLIPPED][3], b[EDITOR3D_MAX_CLIPPED][3];
	for (int i = 0; i < 4; ++i) { a[i][0] = corners[i][0]; a[i][1] = corners[i][1]; a[i][2] = 1; }
	int n = Editor3D_Clip2D (a, 4, b, 0, EditorUI_Left (), true); if (n < 3) return;
	n = Editor3D_Clip2D (b, n, a, 0, EditorUI_Right (), false); if (n < 3) return;
	n = Editor3D_Clip2D (a, n, b, 1, EditorUI_Top (), true); if (n < 3) return;
	n = Editor3D_Clip2D (b, n, a, 1, EditorUI_Bottom (), false); if (n < 3) return;
	Draw_EditorPolygonColor (cbx, (const float (*)[3])a, n, rgba, false);
}
/* Red, green and blue for X, Y and Z; the arrow in use, or under the
 * pointer, is white. */
static void EditorUI_DrawGizmo (cb_context_t *cbx)
{
	static const float colors[3][4] = {{0.93f, 0.27f, 0.24f, 1}, {0.36f, 0.80f, 0.30f, 1}, {0.30f, 0.54f, 1.0f, 1}}, white[4] = {1, 1, 1, 1};
	editor_gizmo_t g;
	if (!EditorUI_Gizmo (&g)) return;
	const int hot = ui.drag == EDIT_DRAG_GIZMO ? ui.gizmo_axis : EditorControls_PointerBusy () ? -1 : EditorUI_GizmoAxisAt (ui.mouse_x, ui.mouse_y);
	const float scale = EditorUI_Scale (), half = 1.5f * scale, head = 4.5f * scale;
	for (int axis = 0; axis < 3; ++axis)
	{
		if (!g.shown[axis]) continue;
		const float *color = axis == hot ? white : colors[axis];
		const float dx = g.tip[axis][0] - g.base[0], dy = g.tip[axis][1] - g.base[1], length = sqrtf (dx * dx + dy * dy);
		if (length < 1) continue;
		const float ux = dx / length, uy = dy / length, nx = -uy * half, ny = ux * half;
		const float sx = g.base[0] + ux * 6 * scale, sy = g.base[1] + uy * 6 * scale;
		const float shaft[4][2] = {{sx + nx, sy + ny}, {g.tip[axis][0] + nx, g.tip[axis][1] + ny}, {g.tip[axis][0] - nx, g.tip[axis][1] - ny}, {sx - nx, sy - ny}};
		const float tx = g.tip[axis][0], ty = g.tip[axis][1];
		const float tip[4][2] = {{tx - head, ty - head}, {tx + head, ty - head}, {tx + head, ty + head}, {tx - head, ty + head}};
		EditorUI_DrawOverlayQuad (cbx, shaft, color); EditorUI_DrawOverlayQuad (cbx, tip, color);
	}
}
static qboolean EditorUI_ModelBounds (int index,vec3_t corners[8])
{
	if(!ui.api.point_model_bounds || !ui.api.point_model_bounds(ui.api.context,index,corners))return false;
	if(ui.drag==EDIT_DRAG_POINT && ui.drag_index==index)
		for(unsigned v=0;v<8;++v)for(unsigned a=0;a<3;++a)corners[v][a]+=ui.point_preview[a]-ui.point_original[a];
	return true;
}
void EditorUI_GetInspectorState (editor_inspector_state_t *state)
{
	if (!state) return;
	memset (state, 0, sizeof (*state)); state->index = -1;
	state->supported = ui.api.sector_collision_enabled && ui.api.sector_set_collision_enabled;
	state->model_supported = ui.api.point_model && ui.api.point_set_model && ui.api.point_create_model;
	state->light_color_supported = ui.api.point_light_color && ui.api.point_set_light_color;
	state->supported |= state->model_supported || state->light_color_supported;
	state->script_supported = ui.api.world_script && ui.api.set_world_script;
	if (state->script_supported)
	{
		const char *script = ui.api.world_script (ui.api.context);
		q_strlcpy (state->world_script, script ? script : "", sizeof (state->world_script));
	}
	if (ui.api.sector_revision) state->revision = ui.api.sector_revision (ui.api.context);
	state->count = EditorUI_SelectionCount ();
	/* Several items have no shared properties to edit yet. */
	if (state->count > 1) { state->kind = EDITOR_INSPECT_MULTIPLE; return; }
	int point = EditorUI_PointSelected ();
	if (point >= 0 && ui.api.point_count && point < ui.api.point_count (ui.api.context))
	{
		state->kind = EDITOR_INSPECT_LIGHT; state->index = point;
		if (state->model_supported && ui.api.point_model (ui.api.context, point, &state->model))
		{ state->kind = EDITOR_INSPECT_MODEL; state->collision_enabled = state->model.collision; state->automap_enabled = state->model.automap; }
		if (state->kind == EDITOR_INSPECT_LIGHT && state->light_color_supported)
			state->light_color_supported = ui.api.point_light_color (ui.api.context, point, state->light_color);
		return;
	}
	int sector = EditorUI_Selected ();
	if (sector < 0 || !ui.api.brush_count || sector >= ui.api.brush_count (ui.api.context)) return;
	state->index = sector;
	if (!EditorUI_SectorMode ()) { state->kind = EDITOR_INSPECT_BRUSH; return; }
	int type = ui.api.sector_prop_type ? ui.api.sector_prop_type (ui.api.context, sector) : -1;
	if (type < 0 || type > 3) { state->index = -1; return; }
	state->kind = (editor_inspector_kind_t)(EDITOR_INSPECT_WORLD + type);
	if (state->kind == EDITOR_INSPECT_STATIC && state->supported)
		state->collision_enabled = ui.api.sector_collision_enabled (ui.api.context, sector);
	if (state->kind == EDITOR_INSPECT_MOVABLE && ui.api.sector_stop_player)
		state->stop_player = ui.api.sector_stop_player (ui.api.context, sector);
}
static qboolean EditorUI_DragInProgress (void);
const editor_map_entity_t *EditorUI_Entity (int index)
{
	return ui.active && ui.api.entity && index >= 0 ? ui.api.entity (ui.api.context, index) : NULL;
}
int EditorUI_PropertyEntities (int entities[2])
{
	int count = 0;
	if (!ui.active) return 0;
	editor_inspector_state_t state; EditorUI_GetInspectorState (&state);
	if (state.kind == EDITOR_INSPECT_LIGHT || state.kind == EDITOR_INSPECT_MODEL)
	{
		if (EditorUI_Entity (state.index)) entities[count++] = state.index;
		return count;
	}
	/* The map's own properties, when what is selected has none of its own
	 * to show in their place: nothing, or a room. */
	if (state.kind != EDITOR_INSPECT_NONE && state.kind != EDITOR_INSPECT_WORLD && state.kind != EDITOR_INSPECT_BRUSH) return 0;
	if (EditorUI_Entity (0)) entities[count++] = 0;
	const int spawn = ui.api.spawn_entity ? ui.api.spawn_entity (ui.api.context) : -1;
	if (spawn > 0 && EditorUI_Entity (spawn)) entities[count++] = spawn;
	return count;
}
qboolean EditorUI_SetEntityProperty (int index, const char *key, const char *text)
{
	const editor_map_entity_t *entity = EditorUI_Entity (index);
	if (!entity || !ui.api.entity_set_property || EditorUI_DragInProgress ()) return false;
	if (!EditorSchema_ValidKey (key)) { EditorUI_SetStatus ("A property's name is letters, digits and underscores"); return false; }
	const editor_schema_t *schema = EditorSchema_ForClass (EditorMap_GetProperty (entity, "classname"));
	if (EditorSchema_Hidden (schema, key)) { EditorUI_SetStatus ("That property is set elsewhere in the inspector"); return false; }
	const editor_prop_t *prop = EditorSchema_Find (schema, key);
	char value[EDITOR_PROP_VALUE_MAX], error[160];
	if (!EditorSchema_Normalize (prop, text, value, error, sizeof (error))) { EditorUI_SetStatus (error); return false; }
	/* Under the spelling the map already uses for it, if it has one. */
	const char *authored_key = prop ? EditorSchema_AuthoredKey (prop, entity) : key;
	const char *authored = EditorMap_GetProperty (entity, authored_key);
	/* Nothing to do: the same text, nothing typed for what is not there, or
	 * the default typed for what is not there. */
	if (authored ? !strcmp (authored, value) : (!*value || (prop && !strcmp (prop->fallback, value)))) return true;
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	const qboolean changed = ui.api.entity_set_property (ui.api.context, index, authored_key, value);
	if (!changed) EditorUI_FallbackError (old_status, "Could not change the property");
	return changed;
}
qboolean EditorUI_SetInspectorScript (const editor_inspector_state_t *selection, const char *path)
{
	editor_inspector_state_t now; EditorUI_GetInspectorState (&now);
	if (!selection || !selection->script_supported || !now.script_supported ||
		(selection->kind != EDITOR_INSPECT_WORLD && selection->kind != EDITOR_INSPECT_BRUSH) || selection->kind != now.kind ||
		selection->index != now.index || selection->revision != now.revision || ui.drag != EDIT_DRAG_NONE)
	{
		EditorUI_SetStatus ("Selection changed; script was not modified");
		return false;
	}
	return ui.api.set_world_script (ui.api.context, path);
}
qboolean EditorUI_SetInspectorCollision (const editor_inspector_state_t *selection, qboolean enabled)
{
	editor_inspector_state_t now; EditorUI_GetInspectorState (&now);
	if (!selection || !selection->supported || !now.supported || (now.kind != EDITOR_INSPECT_STATIC && now.kind != EDITOR_INSPECT_MODEL) ||
		selection->kind != now.kind || selection->index != now.index || selection->revision != now.revision || ui.drag != EDIT_DRAG_NONE)
	{
		EditorUI_SetStatus ("Selection changed; collision was not modified");
		return false;
	}
	if (now.kind == EDITOR_INSPECT_MODEL)
	{ editor_map_model_t model = now.model; model.collision = enabled; return EditorUI_SetInspectorModel (selection, &model); }
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	if (!ui.api.sector_set_collision_enabled (ui.api.context, now.index, enabled))
	{
		EditorUI_FallbackError (old_status, "Could not change collision");
		return false;
	}
	return true;
}
qboolean EditorUI_SetInspectorStopPlayer (const editor_inspector_state_t *selection, qboolean enabled)
{
	editor_inspector_state_t now; EditorUI_GetInspectorState (&now);
	if (!selection || !ui.api.sector_set_stop_player || !ui.api.sector_stop_player || now.kind != EDITOR_INSPECT_MOVABLE ||
		selection->kind != now.kind || selection->index != now.index || selection->revision != now.revision || ui.drag != EDIT_DRAG_NONE)
	{
		EditorUI_SetStatus ("Selection changed; Stop Player was not modified");
		return false;
	}
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	if (!ui.api.sector_set_stop_player (ui.api.context, now.index, enabled))
	{
		EditorUI_FallbackError (old_status, "Could not change Stop Player");
		return false;
	}
	return true;
}
qboolean EditorUI_SetInspectorAutomap (const editor_inspector_state_t *selection, qboolean enabled)
{
	editor_inspector_state_t now; EditorUI_GetInspectorState (&now);
	if (!selection || !now.model_supported || now.kind != EDITOR_INSPECT_MODEL ||
		selection->kind != now.kind || selection->index != now.index || selection->revision != now.revision || ui.drag != EDIT_DRAG_NONE)
	{
		EditorUI_SetStatus ("Selection changed; the map flag was not modified");
		return false;
	}
	editor_map_model_t model = now.model; model.automap = enabled;
	return EditorUI_SetInspectorModel (selection, &model);
}
qboolean EditorUI_SetInspectorCharacter (const editor_inspector_state_t *selection, qboolean enabled)
{
	editor_inspector_state_t now; EditorUI_GetInspectorState (&now);
	if (!selection || !now.model_supported || now.kind != EDITOR_INSPECT_MODEL ||
		selection->kind != now.kind || selection->index != now.index || selection->revision != now.revision || ui.drag != EDIT_DRAG_NONE)
	{
		EditorUI_SetStatus ("Selection changed; the model was not modified");
		return false;
	}
	editor_map_model_t model = now.model; model.character = enabled;
	return EditorUI_SetInspectorModel (selection, &model);
}
qboolean EditorUI_SetInspectorLightColor (const editor_inspector_state_t *selection, const double rgb[3])
{
	editor_inspector_state_t now; EditorUI_GetInspectorState (&now);
	if (!selection || !rgb || !selection->light_color_supported || !now.light_color_supported || now.kind != EDITOR_INSPECT_LIGHT ||
		selection->kind != now.kind || selection->index != now.index || selection->revision != now.revision || ui.drag != EDIT_DRAG_NONE)
	{ EditorUI_SetStatus ("Selection changed; light color was not modified"); return false; }
	for (unsigned i = 0; i < 3; ++i)
		if (!isfinite (rgb[i]) || rgb[i] < 0 || rgb[i] > 1)
		{ EditorUI_SetStatus ("Light RGB channels must be between 0 and 255"); return false; }
	return ui.api.point_set_light_color (ui.api.context, now.index, rgb);
}
qboolean EditorUI_SetInspectorModel (const editor_inspector_state_t *selection, const editor_map_model_t *model)
{
	editor_inspector_state_t now; EditorUI_GetInspectorState (&now);
	if (!selection || !model || !selection->model_supported || !now.model_supported || now.kind != EDITOR_INSPECT_MODEL ||
		selection->kind != now.kind || selection->index != now.index || selection->revision != now.revision || ui.drag != EDIT_DRAG_NONE)
	{ EditorUI_SetStatus ("Selection changed; model was not modified"); return false; }
	return ui.api.point_set_model (ui.api.context, now.index, model);
}
qboolean EditorUI_CreateModel (const char *path)
{
	if (!ui.api.point_create_model || ui.drag != EDIT_DRAG_NONE) return false;
	vec3_t origin;
	if (ui.perspective)
	{
		vec3_t forward, right, up; Editor3D_Basis (forward, right, up);
		VectorMA (ui.camera, 96, forward, origin);
	}
	else VectorCopy (ui.center, origin);
	for (unsigned axis = 0; axis < 3; ++axis) origin[axis] = EditorUI_Snap (origin[axis]);
	return ui.api.point_create_model (ui.api.context, path, origin);
}
static int EditorUI_PickPoint (float x, float y, vec3_t position)
{
	if (!ui.api.point_count || !ui.api.point_origin) return -1;
	int best = -1, count = ui.api.point_count (ui.api.context); float radius2 = 12.0f * 12.0f;
	for (int i = 0; i < count; ++i)
	{
		vec3_t point; float sx, sy;
		if (!ui.api.point_origin (ui.api.context, i, point)) continue;
		EditorUI_WorldToScreen (point[EditorUI_HAxis ()], point[EditorUI_VAxis ()], &sx, &sy);
		float dx = sx - x, dy = sy - y, d = dx * dx + dy * dy;
		if (d < radius2) { radius2 = d; best = i; VectorCopy (point, position); }
	}
	return best;
}
static const char *EditorUI_PropName (int type)
{
	static const char *const names[] = {"world", "prop_static", "prop_dynamic", "prop_movable"};
	return type >= 0 && type < (int)countof (names) ? names[type] : "unknown";
}
static void EditorUI_Create (const vec3_t mins, const vec3_t maxs)
{
	if (EditorUI_SectorMode () && ui.create_prop_type)
	{
		char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
		if (!ui.api.sector_create_prop || !ui.api.sector_create_prop (ui.api.context, mins, maxs, ui.create_prop_type))
			EditorUI_FallbackError (old_status, "Could not create sector prop");
	}
	else if (ui.api.create_box) ui.api.create_box (ui.api.context, mins, maxs);
}
static int EditorUI_Pick (float x, float y)
{
	const int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	int count = ui.api.brush_count && ui.api.brush_bounds ? ui.api.brush_count (ui.api.context) : 0;
	/* Draw order and hit priority agree, including overlapping brushes. */
	for (int i = count - 1; i >= 0; --i)
	{
		if (EditorUI_SectorMode () && ui.api.brush_face_count && ui.api.brush_face_vertices)
		{
			int faces = ui.api.brush_face_count (ui.api.context, i);
			for (int f = 0; f < faces; ++f)
			{
				vec3_t verts[EDITOR3D_MAX_FACE];
				int n = ui.api.brush_face_vertices (ui.api.context, i, f, verts, EDITOR3D_MAX_FACE);
				qboolean inside = false;
				if (n < 3 || n > EDITOR3D_MAX_FACE) continue;
				for (int a = 0, b = n - 1; a < n; b = a++)
				{
					float ay = verts[a][v], by = verts[b][v];
					if ((ay > y) != (by > y) && x < verts[a][h] + (y - ay) * (verts[b][h] - verts[a][h]) / (by - ay)) inside = !inside;
				}
				if (inside) return i;
			}
			continue;
		}
		vec3_t mins, maxs;
		if (ui.api.brush_bounds (ui.api.context, i, mins, maxs) && x >= mins[h] && x <= maxs[h] && y >= mins[v] && y <= maxs[v])
			return i;
	}
	return -1;
}
/* An orthographic vertex pick uses screen distance, preferring the selected
 * sector. Hidden-axis distance breaks ties for overlapping projections. */
static int EditorUI_PickVertex (int x, int y, int *vertex_out, vec3_t position)
{
	if (!ui.api.brush_count || !ui.api.sector_vertex_count || !ui.api.sector_vertex) return -1;
	int h = EditorUI_HAxis (), v = EditorUI_VAxis (), depth = EditorUI_DepthAxis ();
	int selected = EditorUI_Selected (), sectors = ui.api.brush_count (ui.api.context);
	for (int pass = 0; pass < 2; ++pass)
	{
		int best_sector = -1, best_vertex = -1; float best = 14.0f * 14.0f, best_depth = FLT_MAX;
		for (int sector = 0; sector < sectors; ++sector)
		{
			if ((pass == 0 && sector != selected) || (pass == 1 && sector == selected)) continue;
			int count = ui.api.sector_vertex_count (ui.api.context, sector);
			for (int vertex = 0; vertex < count; ++vertex)
			{
				vec3_t point; float sx, sy;
				if (!ui.api.sector_vertex (ui.api.context, sector, vertex, point)) continue;
				EditorUI_WorldToScreen (point[h], point[v], &sx, &sy);
				float dx = sx - x, dy = sy - y, distance = dx * dx + dy * dy;
				float z = fabsf (point[depth] - ui.center[depth]);
				if (distance > best || (distance == best && z >= best_depth)) continue;
				best = distance; best_depth = z; best_sector = sector; best_vertex = vertex; VectorCopy (point, position);
			}
		}
		if (best_sector >= 0) { *vertex_out = best_vertex; return best_sector; }
	}
	return -1;
}
static qboolean EditorUI_SnapOrthoVertex (const vec3_t raw, vec3_t out)
{
	ui.vertex_snap = false;
	if (!ui.api.brush_count || !ui.api.sector_vertex_count || !ui.api.sector_vertex) return false;
	int h = EditorUI_HAxis (), v = EditorUI_VAxis (), depth = EditorUI_DepthAxis ();
	float best = EDITOR3D_VERTEX_SNAP_DISTANCE * EDITOR3D_VERTEX_SNAP_DISTANCE;
	int sectors = ui.api.brush_count (ui.api.context);
	for (int sector = 0; sector < sectors; ++sector)
	{
		int count = ui.api.sector_vertex_count (ui.api.context, sector);
		for (int vertex = 0; vertex < count; ++vertex)
		{
			vec3_t point;
			if ((sector == ui.drag_index && vertex == ui.sector_vertex) ||
				!ui.api.sector_vertex (ui.api.context, sector, vertex, point)) continue;
			if (!isfinite (point[0]) || !isfinite (point[1]) || !isfinite (point[2])) continue;
			if (ui.api.sector_vertex_coincident && ui.api.sector_vertex_coincident (ui.api.context, ui.drag_index, ui.sector_vertex, sector, vertex)) continue;
			vec3_t source_offset; VectorSubtract (point, ui.vertex_origin, source_offset);
			if (ui.api.sector_vertex_coincident && DotProduct (source_offset, source_offset) == 0) continue;
			if (!ui.api.sector_vertex_coincident && DotProduct (source_offset, source_offset) < 0.000001f &&
				(!ui.api.sector_same_vertex || ui.api.sector_same_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, sector, vertex))) continue;
			/* A 2D view cannot establish a different hidden coordinate. */
			if (ui.api.sector_vertex_same_axis ?
				!ui.api.sector_vertex_same_axis (ui.api.context, ui.drag_index, ui.sector_vertex, sector, vertex, depth) :
				fabsf (point[depth] - raw[depth]) > 0.0001f) continue;
			float dx = point[h] - raw[h], dy = point[v] - raw[v], distance = dx * dx + dy * dy;
			if (distance >= best || distance * ui.zoom * ui.zoom > EDITOR3D_VERTEX_SNAP_PIXELS * EDITOR3D_VERTEX_SNAP_PIXELS) continue;
			best = distance; VectorCopy (point, out); ui.vertex_snap = true;
			ui.vertex_snap_sector = sector; ui.vertex_snap_vertex = vertex;
		}
	}
	return ui.vertex_snap;
}
static void EditorUI_UpdateDrag (void)
{
	const int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	float raw_x, raw_y;
	EditorUI_ScreenToWorld ((float)ui.mouse_x, (float)ui.mouse_y, &raw_x, &raw_y);
	float x = EditorUI_Snap (raw_x), y = EditorUI_Snap (raw_y);
	if (ui.drag == EDIT_DRAG_GIZMO) { EditorUI_UpdateGizmo (); return; }
	if (ui.drag == EDIT_DRAG_VERTEX)
	{
		float mx = ui.mouse_x - ui.start_x, my = ui.mouse_y - ui.start_y;
		if (mx * mx + my * my > EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD) ui.vertex_dragged = true;
		if (!ui.vertex_dragged) { VectorCopy (ui.vertex_origin, ui.vertex_preview); ui.vertex_snap = false; return; }
		vec3_t raw; VectorCopy (ui.vertex_origin, raw);
		raw[h] += raw_x - ui.anchor_x; raw[v] += raw_y - ui.anchor_y;
		if (!EditorUI_SnapOrthoVertex (raw, ui.vertex_preview))
		{
			VectorCopy (ui.vertex_origin, ui.vertex_preview);
			if (fabsf (raw[h] - ui.vertex_origin[h]) > 0.0001f) ui.vertex_preview[h] = EditorUI_Snap (raw[h]);
			if (fabsf (raw[v] - ui.vertex_origin[v]) > 0.0001f) ui.vertex_preview[v] = EditorUI_Snap (raw[v]);
		}
	}
	else if (ui.drag == EDIT_DRAG_POINT || ui.drag == EDIT_DRAG_NODE)
	{
		VectorCopy (ui.point_original, ui.point_preview);
		float mx = ui.mouse_x - ui.start_x, my = ui.mouse_y - ui.start_y;
		if (mx * mx + my * my <= EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD) return;
		float dx = raw_x - ui.anchor_x, dy = raw_y - ui.anchor_y;
		if (fabsf (dx) > 0.0001f) ui.point_preview[h] = EditorUI_Snap (ui.point_original[h] + dx);
		if (fabsf (dy) > 0.0001f) ui.point_preview[v] = EditorUI_Snap (ui.point_original[v] + dy);
	}
	else if (ui.drag == EDIT_DRAG_CREATE)
	{
		ui.preview_mins[h] = q_min (ui.anchor_x, x); ui.preview_maxs[h] = q_max (ui.anchor_x, x);
		ui.preview_mins[v] = q_min (ui.anchor_y, y); ui.preview_maxs[v] = q_max (ui.anchor_y, y);
	}
	else if (ui.drag == EDIT_DRAG_MOVE)
	{
		VectorCopy (ui.original_mins, ui.preview_mins); VectorCopy (ui.original_maxs, ui.preview_maxs);
		float mx = ui.mouse_x - ui.start_x, my = ui.mouse_y - ui.start_y;
		if (mx * mx + my * my <= EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD) return;
		float dx = raw_x - ui.anchor_x, dy = raw_y - ui.anchor_y;
		dx = fabsf (dx) > 0.0001f ? EditorUI_Snap (ui.original_mins[h] + dx) - ui.original_mins[h] : 0;
		dy = fabsf (dy) > 0.0001f ? EditorUI_Snap (ui.original_mins[v] + dy) - ui.original_mins[v] : 0;
		ui.preview_mins[h] += dx; ui.preview_maxs[h] += dx;
		ui.preview_mins[v] += dy; ui.preview_maxs[v] += dy;
	}
	else if (ui.drag == EDIT_DRAG_RESIZE)
	{
		VectorCopy (ui.original_mins, ui.preview_mins); VectorCopy (ui.original_maxs, ui.preview_maxs);
		ui.preview_maxs[h] = q_max (ui.preview_mins[h] + ui.grid, x);
		ui.preview_mins[v] = q_min (ui.preview_maxs[v] - ui.grid, y);
	}
}
void EditorUI_Update (void)
{
	if (!ui.active) return;
	if (ui.drag == EDIT_DRAG_POINT && ui.api.sector_revision && ui.point_revision != ui.api.sector_revision (ui.api.context))
	{
		ui.drag = EDIT_DRAG_NONE;
		EditorUI_SetStatus ("Light move cancelled: document changed");
	}
	EditorUI_SnapshotNodes ();
	/* A point entity picked in the map selects the node of the same targetname,
	 * if there is one; the node panel follows it, and may be moved on by the
	 * editor_node_select command until another point is picked. */
	{
		static int followed = -2;
		const int  point = EditorUI_PointSelected ();
		if (point != followed)
		{
			followed = point;
			const editor_map_entity_t *entity = point >= 0 ? EditorUI_Entity (point) : NULL;
			const char				  *name = entity ? EditorMap_GetProperty (entity, "targetname") : NULL;
			if (name && *name) EditorNodeInspector_SelectByName (name);
		}
	}
	if (ui.last_face_click.valid && !Editor3D_SameFaceClickView (&ui.last_face_click)) ui.last_face_click.valid = false;
	if (ui.face_press.valid && !Editor3D_SameFaceClickView (&ui.face_press))
	{
		ui.face_press.valid = false;
		ui.last_face_click.valid = false;
	}
	if (ui.portal_sector >= 0 && ui.api.sector_revision && ui.portal_revision != ui.api.sector_revision (ui.api.context))
	{
		EditorUI_ClearPendingPortal ();
		ui.message[0] = 0;
	}
	if (ui.knife_pending && ui.api.sector_revision && ui.knife_revision != ui.api.sector_revision (ui.api.context))
	{
		ui.knife_pending = ui.knife_preview_valid = false;
		EditorUI_SetStatus ("Knife cut cancelled: sector changed");
	}
	int x, y;
	IN_GetMousePos (&x, &y);
	EditorControls_Update (x, y);
	if (ui.perspective)
	{
		Editor3D_Update (x, y);
		ui.mouse_x = x; ui.mouse_y = y;
		return;
	}
	if (ui.drag == EDIT_DRAG_PAN)
	{
		ui.center[EditorUI_HAxis ()] -= (x - ui.mouse_x) / ui.zoom;
		ui.center[EditorUI_VAxis ()] += (y - ui.mouse_y) / ui.zoom;
	}
	ui.mouse_x = x; ui.mouse_y = y;
	if (ui.drag != EDIT_DRAG_NONE && ui.drag != EDIT_DRAG_PAN)
		EditorUI_UpdateDrag ();
}

/* ---- Actions ----
 * Every command the keyboard can reach is an entry in the action registry
 * (editor_actions.h). Mouse buttons, the wheel and the held camera keys are
 * continuous input and stay in the view code below. */
static qboolean EditorUI_DragInProgress (void)
{
	if (ui.drag == EDIT_DRAG_NONE) return false;
	EditorUI_SetStatus ("Finish the current drag first"); return true;
}
static bool EditorUI_IsSectorDocument (void *user) { (void)user; return EditorUI_SectorMode (); }
static bool EditorUI_FaceSelected (void *user)
{
	(void)user;
	return ui.perspective && EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_FACE &&
		ui.selected_face_count > 0 && ui.sector_face >= 0;
}
static void EditorUI_ActSession (void *user)
{
	editor_ui_action_t action = (editor_ui_action_t)(intptr_t)user;
	if (!ui.api.action) return;
	/* Undo and redo bring back a selection, but face and vertex numbers
	 * belong to the document as it was. */
	if (action == EDITOR_UI_UNDO || action == EDITOR_UI_REDO)
	{
		if (EditorUI_DragInProgress ()) return;
		EditorUI_ClearPendingPortal (); EditorUI_ResetFaceCycle (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
	}
	ui.api.action (ui.api.context, action);
	if ((action == EDITOR_UI_UNDO || action == EDITOR_UI_REDO) && ui.sector_mode != EDIT_SECTOR_VOLUME) EditorUI_ReduceToPrimary ();
}
/* File commands go through the dialogs, which ask about unsaved changes. */
static void EditorUI_ActFileNew (void *user) { (void)user; EditorDialogs_New (); }
static void EditorUI_ActFileOpen (void *user) { (void)user; EditorDialogs_Open (); }
static void EditorUI_ActFileSave (void *user) { (void)user; EditorDialogs_Save (); }
static void EditorUI_ActFileSaveAs (void *user) { (void)user; EditorDialogs_SaveAs (); }
static void EditorUI_ActOpenRecent (void *user) { EditorDialogs_OpenRecent ((int)(intptr_t)user); }
static bool EditorUI_HasRecent (void *user) { return *EditorDialogs_RecentLabel ((int)(intptr_t)user) != 0; }
static bool EditorUI_CanSaveAs (void *user) { (void)user; return ui.api.document_save_as != NULL; }
static bool EditorUI_CanOpen (void *user) { (void)user; return ui.api.document_open != NULL; }
static bool EditorUI_CanNew (void *user) { (void)user; return ui.api.document_new != NULL; }
static void EditorUI_ActPalette (void *user) { (void)user; EditorDialogs_Palette (); }
static void EditorUI_ActShortcuts (void *user) { (void)user; EditorDialogs_Shortcuts (); }
static void EditorUI_ActInspector (void *user)
{
	(void)user;
	if (!EditorUI_DragInProgress () && EditorControls_ToggleInspector ()) EditorUI_SetStatus ("Properties inspector toggled");
}
static bool EditorUI_InspectorOpen (void *user) { (void)user; return EditorControls_InspectorOpen (); }
static bool EditorUI_CanDuplicate (void *user) { (void)user; return ui.api.duplicate_selected != NULL; }
static void EditorUI_ActDuplicate (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection (); ui.api.duplicate_selected (ui.api.context);
}
/* Commands that place something aim with the pointer when a shortcut ran
 * them and the pointer is over the scene. Run any other way, as from a menu
 * whose dropdown lies over the scene, they use the middle of the viewport.
 * Returns the pointer position to restore afterwards. */
static void EditorUI_AimPlacement (int saved[2])
{
	saved[0] = ui.mouse_x; saved[1] = ui.mouse_y;
	if (ui.place_override) { ui.mouse_x = ui.place_x; ui.mouse_y = ui.place_y; return; }
	if (ui.shortcut_dispatch && EditorUI_InViewport (ui.mouse_x, ui.mouse_y)) return;
	ui.mouse_x = (int)EditorUI_CenterX (); ui.mouse_y = (int)EditorUI_CenterY ();
}
static void EditorUI_ActCreateLight (void *user)
{
	(void)user;
	if (!ui.api.point_create_light || EditorUI_DragInProgress ()) return;
	int saved[2]; EditorUI_AimPlacement (saved);
	if (ui.perspective) Editor3D_PlaceLight ();
	else
	{
		int h = EditorUI_HAxis (), v = EditorUI_VAxis (), depth = EditorUI_DepthAxis ();
		vec3_t point, mins, maxs; EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &point[h], &point[v]);
		point[h] = EditorUI_Snap (point[h]); point[v] = EditorUI_Snap (point[v]);
		int sector = EditorUI_Selected ();
		point[depth] = sector >= 0 && ui.api.brush_bounds && ui.api.brush_bounds (ui.api.context, sector, mins, maxs) ?
			(mins[depth] + maxs[depth]) * 0.5f : (ui.ortho_view == EDIT_ORTHO_TOP ? ui.camera[2] : ui.center[depth]);
		point[depth] = EditorUI_Snap (point[depth]); ui.api.point_create_light (ui.api.context, point);
	}
	ui.mouse_x = saved[0]; ui.mouse_y = saved[1];
	EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
}
/* Where a new node goes: in 3D on the surface under the aim (half a 32-unit
 * cube out from it, so a default body rests on it) or 128 units ahead if
 * there is none; in 2D under the aim, at the depth a light would take. On
 * the grid either way. */
static qboolean EditorUI_NodePoint (vec3_t point)
{
	if (ui.perspective)
	{
		vec3_t ray, hit; Editor3D_Ray (ui.mouse_x, ui.mouse_y, ray);
		float length = sqrtf (DotProduct (ray, ray));
		if (length < 0.0001f) return false;
		VectorScale (ray, 1.0f / length, ray);
		int polygon = -1;
		const int sector = Editor3D_Pick (ui.mouse_x, ui.mouse_y, hit, &polygon, NULL, EDIT_PICK_OPAQUE);
		if (sector >= 0) VectorMA (hit, -16.0f, ray, point);
		else VectorMA (ui.camera, 128.0f, ray, point);
		for (int i = 0; i < 3; ++i) point[i] = EditorUI_Snap (point[i]);
		return true;
	}
	int h = EditorUI_HAxis (), v = EditorUI_VAxis (), depth = EditorUI_DepthAxis ();
	vec3_t mins, maxs; EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &point[h], &point[v]);
	point[h] = EditorUI_Snap (point[h]); point[v] = EditorUI_Snap (point[v]);
	int sector = EditorUI_Selected ();
	point[depth] = sector >= 0 && ui.api.brush_bounds && ui.api.brush_bounds (ui.api.context, sector, mins, maxs) ?
		(mins[depth] + maxs[depth]) * 0.5f : (ui.ortho_view == EDIT_ORTHO_TOP ? ui.camera[2] : ui.center[depth]);
	point[depth] = EditorUI_Snap (point[depth]);
	return true;
}
qboolean EditorUI_NodePlacement (vec3_t point)
{
	if (!ui.active) return false;
	int saved[2]; EditorUI_AimPlacement (saved);
	const qboolean placed = EditorUI_NodePoint (point);
	ui.mouse_x = saved[0]; ui.mouse_y = saved[1];
	return placed;
}
void EditorUI_SelectNode (editor_node_id_t id)
{
	EditorNodeInspector_Select (id);
	if (id != EDITOR_NODE_NONE && ui.active && !EditorUI_DragInProgress ())
	{
		/* the node is the selection now: the map's is let go */
		EditorUI_SelectOnly ((editor_item_t){EDITOR_ITEM_VOLUME, -1});
		EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
	}
	EditorUI_SnapshotNodes ();
}
static void EditorUI_ActCreateNode (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	vec3_t point;
	if (!EditorUI_NodePlacement (point)) return;
	char name[32]; EditorNodeUI_UniqueName (name, sizeof (name));
	const editor_node_id_t id = EditorNodeUI_PlacePoint (name, point, EDITOR_NODE_NONE);
	if (id == EDITOR_NODE_NONE) { EditorUI_SetStatus ("Could not create a node"); return; }
	EditorUI_SelectNode (id);
	char message[96]; q_snprintf (message, sizeof (message), "Created %s at %.0f %.0f %.0f", name, point[0], point[1], point[2]);
	EditorUI_SetStatus (message);
}
/* Everything that can be selected, in whole-sector editing. */
static bool EditorUI_CanSelectAll (void *user)
{ (void)user; return EditorUI_MultiSelect () && EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VOLUME; }
static void EditorUI_ActSelectAll (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	editor_item_t primary; vec3_t origin;
	const int had = ui.api.selection_count (ui.api.context);
	const qboolean keep = had > 0 && ui.api.selection_item (ui.api.context, had - 1, &primary);
	const int volumes = ui.api.brush_count ? ui.api.brush_count (ui.api.context) : 0;
	const int points = ui.api.point_count && ui.api.point_origin ? ui.api.point_count (ui.api.context) : 0;
	EditorSelection_Clear (&ui_selection_scratch);
	for (int i = 0; i < volumes; ++i) EditorSelection_Add (&ui_selection_scratch, (editor_item_t){EDITOR_ITEM_VOLUME, i});
	for (int i = 0; i < points; ++i)
		if (ui.api.point_origin (ui.api.context, i, origin)) EditorSelection_Add (&ui_selection_scratch, (editor_item_t){EDITOR_ITEM_POINT, i});
	if (keep) EditorSelection_Add (&ui_selection_scratch, primary); /* stays primary */
	EditorUI_StoreSelection (); EditorUI_ClearPendingPortal ();
	const int now = ui.api.selection_count (ui.api.context);
	char message[64]; q_snprintf (message, sizeof (message), "Selected %d item%s", now, now == 1 ? "" : "s");
	EditorUI_SetStatus (message);
}
static bool EditorUI_CanSelectNone (void *user) { (void)user; return EditorUI_SelectionCount () > 0; }
static void EditorUI_ActSelectNone (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	if (ui.api.select) ui.api.select (ui.api.context, -1); /* selecting no volume replaces the whole selection */
	EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
}
/* Joining rooms: at least two volumes selected, and nothing else. */
static bool EditorUI_CanMerge (void *user)
{
	(void)user;
	/* The tools that work on one sector never leave several selected. */
	if (!ui.api.selection_merge || !EditorUI_MultiSelect () || !EditorUI_SectorMode ()) return false;
	editor_item_t item; const int count = ui.api.selection_count (ui.api.context);
	for (int i = 0; i < count; ++i)
		if (!ui.api.selection_item (ui.api.context, i, &item) || item.kind != EDITOR_ITEM_VOLUME) return false;
	return count >= 2;
}
static void EditorUI_ActMerge (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
	if (!ui.api.selection_merge (ui.api.context)) EditorUI_FallbackError (old_status, "Merge rejected; the rooms must be joined by portals");
}
/* Brushes, or sector props, named so a node's Geometry can point at them.
 * A world room is still offered: choosing it explains why a room cannot be. */
static bool EditorUI_CanReference (void *user)
{
	(void)user;
	if (!ui.api.selection_reference || !EditorUI_MultiSelect () || EditorUI_DragInProgress ()) return false;
	editor_item_t item; const int count = ui.api.selection_count (ui.api.context);
	int volumes = 0;
	for (int i = 0; i < count; ++i)
	{
		if (!ui.api.selection_item (ui.api.context, i, &item) || item.kind != EDITOR_ITEM_VOLUME) return false;
		++volumes;
	}
	return volumes >= 1;
}
static void EditorUI_ActReference (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress () || !ui.api.selection_reference) return;
	ui.api.selection_reference (ui.api.context);
}
/* The browser sets the material that new volumes and Apply Material use. */
static bool EditorUI_CanBrowseMaterials (void *user) { (void)user; return ui.api.materials != NULL; }
static void EditorUI_ActBrowseMaterials (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	EditorDialogs_Materials ();
}
static void EditorUI_ActDelete (void *user)
{
	(void)user;
	if (EditorUI_SelectionCount () > 1)
	{
		if (!ui.api.selection_remove || EditorUI_DragInProgress ()) return;
		EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection (); ui.api.selection_remove (ui.api.context);
		return;
	}
	/* A node selected with nothing of the map: the node. Whatever the map
	 * has selected is deleted as before. */
	if (EditorUI_SelectionCount () == 0 && EditorNodeInspector_Selected () != EDITOR_NODE_NONE)
	{
		const editor_node_id_t node = EditorNodeInspector_Selected ();
		if (EditorUI_DragInProgress ()) return;
		if (EditorNodeUI_DeleteNode (node))
		{
			char message[64];
			q_snprintf (message, sizeof (message), "Node %u deleted", (unsigned)node);
			EditorUI_SetStatus (message);
		}
		return;
	}
	int point = EditorUI_PointSelected ();
	if (point >= 0 && ui.api.point_remove) { ui.api.point_remove (ui.api.context, point); return; }
	if (!ui.api.remove_selected) return;
	EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection (); ui.api.remove_selected (ui.api.context);
}
/* Move the selection one grid step along the axis the view looks down (Z in
 * perspective). resize moves only a volume's far bound; points always move. */
static void EditorUI_Nudge (float direction, qboolean resize)
{
	const int axis = ui.perspective ? 2 : EditorUI_DepthAxis (), point = EditorUI_PointSelected ();
	const float delta = direction * ui.grid;
	if (EditorUI_SelectionCount () > 1)
	{
		vec3_t move = {0, 0, 0}; move[axis] = delta;
		if (EditorUI_DragInProgress ()) return;
		if (resize) EditorUI_SetStatus ("Extend and shorten work on one volume at a time");
		else EditorUI_TranslateSelection (move);
		return;
	}
	if (point >= 0 && ui.api.point_origin && ui.api.point_set_origin)
	{
		vec3_t origin;
		if (ui.api.point_origin (ui.api.context, point, origin))
		{ origin[axis] += delta; ui.api.point_set_origin (ui.api.context, point, origin); }
		return;
	}
	int selected = EditorUI_Selected (); vec3_t mins, maxs;
	if (selected < 0 || !ui.api.brush_bounds || !ui.api.set_bounds || !ui.api.brush_bounds (ui.api.context, selected, mins, maxs)) return;
	if (resize) maxs[axis] = q_max (mins[axis] + ui.grid, maxs[axis] + delta);
	else { mins[axis] += delta; maxs[axis] += delta; }
	ui.api.set_bounds (ui.api.context, selected, mins, maxs);
}
/* The grid halves and doubles between one unit and 256. */
static bool EditorUI_CanGrid (void *user) { return (intptr_t)user > 0 ? ui.grid < EDITOR_GRID_MAX : ui.grid > EDITOR_GRID_MIN; }
/* Whether the 3D view draws faces with their materials or in flat colours. */
static bool EditorUI_ShowsMaterials (void *user) { (void)user; return !ui.flat_faces; }
static void EditorUI_ActShowMaterials (void *user)
{
	(void)user;
	ui.flat_faces = !ui.flat_faces;
	EditorUI_SetStatus (ui.flat_faces ? "3D view: flat colours" : "3D view: materials");
}
static void EditorUI_ActGrid (void *user)
{
	if (EditorUI_DragInProgress ()) return;
	ui.grid = (intptr_t)user > 0 ? ui.grid * 2 : ui.grid * 0.5f;
	char message[32]; q_snprintf (message, sizeof (message), "Grid %.0f", ui.grid);
	EditorUI_SetStatus (message);
}
static void EditorUI_ActNudge (void *user) { EditorUI_Nudge ((float)(intptr_t)user, false); }
static void EditorUI_ActResize (void *user) { EditorUI_Nudge ((float)(intptr_t)user, true); }
static void EditorUI_ActView (void *user) { EditorUI_SetView ((editor_ui_view_t)(intptr_t)user); }
static bool EditorUI_ViewIs (void *user) { return EditorUI_GetView () == (editor_ui_view_t)(intptr_t)user; }
static void EditorUI_ActNextView (void *user) { (void)user; EditorUI_SetView ((editor_ui_view_t)((EditorUI_GetView () + 1) % 4)); }
static void EditorUI_ActCreateType (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	if (!ui.api.sector_create_prop) { EditorUI_SetStatus ("Sector prop creation is unavailable"); return; }
	ui.create_prop_type = (ui.create_prop_type + 1) % 4;
	char message[80]; q_snprintf (message, sizeof (message), "Create: %s", EditorUI_PropName (ui.create_prop_type));
	EditorUI_SetStatus (message);
}
static void EditorUI_ActCycleType (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	int sector = EditorUI_Selected ();
	if (sector < 0) { EditorUI_SetStatus ("Select a sector first"); return; }
	if (!ui.api.sector_prop_type || !ui.api.sector_set_prop_type)
	{ EditorUI_SetStatus ("Sector prop types are unavailable"); return; }
	int type = ui.api.sector_prop_type (ui.api.context, sector);
	if (type < 0 || type > 3) { EditorUI_SetStatus ("Invalid sector type"); return; }
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	if (!ui.api.sector_set_prop_type (ui.api.context, sector, (type + 1) % 4))
		EditorUI_FallbackError (old_status, "Could not change sector type");
	else
	{
		char message[80]; q_snprintf (message, sizeof (message), "Sector type: %s", EditorUI_PropName ((type + 1) % 4));
		EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
		EditorUI_ClearPendingPortal (); EditorUI_ResetFaceCycle (); EditorUI_SetStatus (message);
	}
}
/* Ctrl-click collects vertices; Merge welds them into one at their centre,
 * or at the nearest candidate when that position cannot close the shells. */
static bool EditorUI_CanMergeVertices (void *user)
{
	(void)user;
	return EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VERTEX && ui.selected_vertex_count >= 2 && ui.api.sector_merge_vertices != NULL;
}
static void EditorUI_ActMergeVertices (void *user)
{
	(void)user;
	if (ui.selected_vertex_count < 2) { EditorUI_SetStatus ("Ctrl-click at least two vertices, then merge"); return; }
	int sectors[EDITOR3D_MAX_SELECTED_VERTICES], vertices[EDITOR3D_MAX_SELECTED_VERTICES];
	for (int i = 0; i < ui.selected_vertex_count; ++i)
	{ sectors[i] = ui.selected_vertices[i].sector; vertices[i] = ui.selected_vertices[i].vertex; }
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	if (!ui.api.sector_merge_vertices || !ui.api.sector_merge_vertices (ui.api.context, sectors, vertices, ui.selected_vertex_count))
	{ EditorUI_FallbackError (old_status, "Merge rejected; it must preserve valid sectors and portals"); return; }
	EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
	EditorUI_SetStatus ("Vertices merged");
}
/* Keep the chosen edge hard when the world's normals are smoothed. If every
 * chosen edge is already hard, this softens them again. */
static bool EditorUI_CanMarkEdgeSharp (void *user)
{
	(void)user;
	return EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_EDGE && ui.selected_edge_count > 0 &&
		ui.api.sector_edge_sharp && ui.api.sector_set_edges_sharp;
}
static void EditorUI_ActMarkEdgeSharp (void *user)
{
	(void)user;
	if (!EditorUI_CanMarkEdgeSharp (NULL)) { EditorUI_SetStatus ("Select an edge with the Edge tool first"); return; }
	bool all_sharp = true;
	for (int i = 0; i < ui.selected_edge_count && all_sharp; ++i)
	{
		const editor_edge_ref_t *edge = &ui.selected_edges[i];
		all_sharp = ui.api.sector_edge_sharp (ui.api.context, edge->sector, edge->face, edge->edge);
	}
	const qboolean sharp = !all_sharp;
	int sectors[EDITOR3D_MAX_SELECTED_EDGES], faces[EDITOR3D_MAX_SELECTED_EDGES], edges[EDITOR3D_MAX_SELECTED_EDGES];
	for (int i = 0; i < ui.selected_edge_count; ++i)
	{ sectors[i] = ui.selected_edges[i].sector; faces[i] = ui.selected_edges[i].face; edges[i] = ui.selected_edges[i].edge; }
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	if (!ui.api.sector_set_edges_sharp (ui.api.context, sectors, faces, edges, ui.selected_edge_count, sharp))
	{ EditorUI_FallbackError (old_status, sharp ? "Could not mark the edge sharp" : "Could not smooth the edge"); return; }
	EditorUI_SetStatus (sharp ? "Edge kept sharp" : "Edge smoothed");
}
/* Face, vertex and knife are toggles back to whole-sector editing. The
 * orthographic views edit vertices only. */
static bool EditorUI_ModeAvailable (void *user)
{ return EditorUI_SectorMode () && (ui.perspective || (editor_sector_mode_t)(intptr_t)user == EDIT_SECTOR_VERTEX); }
static bool EditorUI_ModeIs (void *user) { return EditorUI_SectorMode () && ui.sector_mode == (editor_sector_mode_t)(intptr_t)user; }
static void EditorUI_ActMode (void *user)
{
	editor_sector_mode_t mode = (editor_sector_mode_t)(intptr_t)user;
	if (!ui.perspective)
	{
		if (mode != EDIT_SECTOR_VERTEX || EditorUI_DragInProgress ()) return;
		ui.sector_mode = ui.sector_mode == EDIT_SECTOR_VERTEX ? EDIT_SECTOR_VOLUME : EDIT_SECTOR_VERTEX; ui.box_tool = false;
		if (ui.sector_mode != EDIT_SECTOR_VOLUME) EditorUI_ReduceToPrimary ();
		EditorUI_ClearFaceSelection (); EditorUI_ClearPendingPortal (); EditorUI_ClearVertexSelection ();
		EditorUI_SetStatus (ui.sector_mode == EDIT_SECTOR_VERTEX ? "Vertex mode" : "Sector mode");
		return;
	}
	EditorUI_ResetFaceCycle ();
	ui.knife_pending = ui.knife_preview_valid = false; ui.box_tool = false;
	ui.sector_mode = ui.sector_mode == mode ? EDIT_SECTOR_VOLUME : mode;
	if (ui.sector_mode != EDIT_SECTOR_VOLUME) EditorUI_ReduceToPrimary ();
	ui.drag = EDIT_DRAG_NONE; if (mode != EDIT_SECTOR_KNIFE) EditorUI_ClearFaceSelection (); else ui.selected_face_count = 0;
	EditorUI_ClearVertexSelection ();
	EditorUI_SetStatus (ui.sector_mode == EDIT_SECTOR_FACE ? "Face mode: click a face, drag to extrude, Ctrl-click to add" :
		ui.sector_mode == EDIT_SECTOR_VERTEX ? "Vertex mode: click near a vertex and drag, Ctrl-click to add" :
		ui.sector_mode == EDIT_SECTOR_EDGE ? "Edge mode: click an edge, Ctrl-click to add, drag to move" :
		ui.sector_mode == EDIT_SECTOR_KNIFE ? "Knife: click one face edge, then another on the same surface" : "Sector mode");
}
/* Back to whole-sector editing from any tool, in any view. */
static bool EditorUI_SelectToolActive (void *user)
{ (void)user; return EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VOLUME && !ui.box_tool; }
static void EditorUI_WholeSectorMode (void)
{
	EditorUI_ResetFaceCycle (); EditorUI_ClearPendingPortal ();
	ui.knife_pending = ui.knife_preview_valid = false;
	ui.sector_mode = EDIT_SECTOR_VOLUME; EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
}
static void EditorUI_ActSelectTool (void *user)
{
	(void)user;
	if ((ui.sector_mode == EDIT_SECTOR_VOLUME && !ui.box_tool) || EditorUI_DragInProgress ()) return;
	EditorUI_WholeSectorMode (); ui.box_tool = false;
	EditorUI_SetStatus ("Sector mode");
}
/* The Box tool draws new volumes wherever it is dragged, over existing ones
 * too. Its key toggles back to selecting. */
static bool EditorUI_BoxToolChecked (void *user) { (void)user; return EditorUI_BoxToolActive (); }
static void EditorUI_ActBoxTool (void *user)
{
	(void)user;
	if (EditorUI_DragInProgress ()) return;
	const qboolean on = !EditorUI_BoxToolActive ();
	EditorUI_WholeSectorMode (); ui.box_tool = on;
	char message[96]; q_snprintf (message, sizeof (message), "Box tool: drag to create a %s", EditorUI_PropName (ui.create_prop_type));
	EditorUI_SetStatus (on ? message : "Sector mode");
}
static void EditorUI_ActLinkPortal (void *user)
{
	(void)user; int sector = EditorUI_Selected ();
	if (ui.portal_sector < 0)
	{
		ui.portal_sector = sector; ui.portal_face = ui.sector_face;
		ui.portal_revision = ui.api.sector_revision ? ui.api.sector_revision (ui.api.context) : 0;
		EditorUI_SetStatus ("Portal source marked; select the matching face and press L");
	}
	else if (ui.api.sector_revision && ui.portal_revision != ui.api.sector_revision (ui.api.context))
	{
		EditorUI_ClearPendingPortal (); EditorUI_SetStatus ("Portal source changed; select it again");
	}
	else if (ui.portal_sector == sector && ui.portal_face == ui.sector_face)
	{
		ui.portal_sector = ui.portal_face = -1; EditorUI_SetStatus ("Portal link cancelled");
	}
	else
	{
		char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
		if (ui.api.sector_link_portal && ui.api.sector_link_portal (ui.api.context, ui.portal_sector, ui.portal_face, sector, ui.sector_face))
		{
			ui.portal_sector = ui.portal_face = -1; EditorUI_ClearFaceSelection (); EditorUI_SetStatus ("Portal linked; select a face to continue");
		}
		else EditorUI_FallbackError (old_status, "Portal link failed; select matching opposite faces");
	}
}
static void EditorUI_ActUnlinkPortal (void *user)
{
	(void)user; int sector = EditorUI_Selected ();
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	if (ui.api.sector_unlink_portal && ui.api.sector_unlink_portal (ui.api.context, sector, ui.sector_face))
	{
		EditorUI_ClearFaceSelection (); EditorUI_ClearPendingPortal (); EditorUI_SetStatus ("Portal unlinked; select a face to continue");
	}
	else EditorUI_FallbackError (old_status, "Could not unlink portal");
}
/* The current material goes on the face chosen with the face tool, or, with
 * the Select tool, on every face of the selected volumes. */
static int EditorUI_SelectedVolumes (void)
{
	editor_item_t item; int volumes = 0;
	if (!EditorUI_MultiSelect ()) return EditorUI_Selected () >= 0;
	for (int i = 0, n = ui.api.selection_count (ui.api.context); i < n; ++i)
		volumes += ui.api.selection_item (ui.api.context, i, &item) && item.kind == EDITOR_ITEM_VOLUME;
	return volumes;
}
qboolean EditorUI_CanApplyMaterial (void)
{
	if (EditorUI_FaceSelected (NULL)) return ui.api.sector_apply_material != NULL;
	return ui.api.selection_apply_material && EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VOLUME && EditorUI_SelectedVolumes () > 0;
}
qboolean EditorUI_ApplyMaterial (void)
{
	if (!EditorUI_CanApplyMaterial () || EditorUI_DragInProgress ()) return false;
	const qboolean face = EditorUI_FaceSelected (NULL);
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	qboolean applied;
	if (face)
	{
		int done = 0;
		for (int i = 0; i < ui.selected_face_count; ++i)
			if (ui.api.sector_apply_material (ui.api.context, ui.selected_faces[i].sector, ui.selected_faces[i].face)) ++done;
		applied = done > 0;
		if (applied)
		{
			if (ui.selected_face_count == 1) EditorUI_SetStatus ("Face material updated");
			else
			{
				const char *name = ui.api.material_current ? ui.api.material_current (ui.api.context) : NULL;
				char message[192];
				q_snprintf (message, sizeof (message), "%s applied to %d faces", name && *name ? name : "Material", done);
				EditorUI_SetStatus (message);
			}
		}
	}
	else
	{
		applied = ui.api.selection_apply_material (ui.api.context);
		if (applied) EditorUI_SetStatus ("Material applied to the selected sectors");
	}
	if (!applied) EditorUI_FallbackError (old_status, "Could not apply the material");
	return applied;
}
/* The chosen faces' alignment, for the dialog that edits it. The dialog
 * shows the primary face and applies the values to every chosen face, as one
 * step in the document. */
static int EditorUI_SelectedFaces (int *sectors, int *faces)
{
	for (int i = 0; i < ui.selected_face_count; ++i)
	{ sectors[i] = ui.selected_faces[i].sector; faces[i] = ui.selected_faces[i].face; }
	return ui.selected_face_count;
}
qboolean EditorUI_CanAlignFace (void)
{
	if (!EditorUI_FaceSelected (NULL) || !ui.api.sector_face_alignment) return false;
	return ui.api.sector_set_faces_alignment != NULL || (ui.selected_face_count == 1 && ui.api.sector_set_face_alignment != NULL);
}
qboolean EditorUI_FaceAlignment (double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	alignment[0] = alignment[1] = alignment[4] = 0; alignment[2] = alignment[3] = alignment[5] = 1;
	if (!EditorUI_CanAlignFace ()) return false;
	double laid[EDITOR_UI_ALIGNMENT_VALUES];
	if (ui.api.sector_face_alignment (ui.api.context, EditorUI_Selected (), ui.sector_face, laid)) memcpy (alignment, laid, sizeof (laid));
	return true;
}
qboolean EditorUI_SetFaceAlignment (const double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	if (!EditorUI_CanAlignFace () || EditorUI_DragInProgress ()) return false;
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	int sectors[EDITOR3D_MAX_SELECTED_FACES], faces[EDITOR3D_MAX_SELECTED_FACES];
	const int count = EditorUI_SelectedFaces (sectors, faces);
	const qboolean changed = ui.api.sector_set_faces_alignment ?
		ui.api.sector_set_faces_alignment (ui.api.context, sectors, faces, count, alignment) :
		ui.api.sector_set_face_alignment (ui.api.context, EditorUI_Selected (), ui.sector_face, alignment);
	if (!changed) EditorUI_FallbackError (old_status, "Could not align the material");
	return changed;
}
qboolean EditorUI_CanFitFace (void)
{
	if (!EditorUI_CanAlignFace ()) return false;
	return ui.api.sector_fit_faces != NULL || (ui.selected_face_count == 1 && ui.api.sector_fit_face != NULL);
}
qboolean EditorUI_FitFace (void)
{
	if (!EditorUI_CanFitFace () || EditorUI_DragInProgress ()) return false;
	char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
	int sectors[EDITOR3D_MAX_SELECTED_FACES], faces[EDITOR3D_MAX_SELECTED_FACES];
	const int count = EditorUI_SelectedFaces (sectors, faces);
	const qboolean fitted = ui.api.sector_fit_faces ?
		ui.api.sector_fit_faces (ui.api.context, sectors, faces, count) :
		ui.api.sector_fit_face (ui.api.context, EditorUI_Selected (), ui.sector_face);
	if (!fitted) EditorUI_FallbackError (old_status, "Could not fit the material to the face");
	return fitted;
}
static bool EditorUI_CanAlignFaceAction (void *user) { (void)user; return EditorUI_CanAlignFace (); }
static void EditorUI_ActAlignFace (void *user) { (void)user; EditorDialogs_Alignment (); }
static bool EditorUI_CanFitFaceAction (void *user) { (void)user; return EditorUI_CanFitFace (); }
static void EditorUI_ActFitFace (void *user) { (void)user; EditorUI_FitFace (); }
static bool EditorUI_CanApplyMaterialAction (void *user) { (void)user; return EditorUI_CanApplyMaterial (); }
static void EditorUI_ActApplyMaterial (void *user) { (void)user; EditorUI_ApplyMaterial (); }
/* Extrude every chosen face along its own normal by one grid step; Shift
 * recesses instead. The face drag remains available for a live distance. */
static qboolean EditorUI_CanExtrudeFace (void)
{
	return EditorUI_FaceSelected (NULL) && ui.api.sector_move_face && ui.api.sector_source_face_vertices;
}
typedef struct { int sector, face; vec3_t delta; } editor_face_move_t;
static void EditorUI_ExtrudeFaces (qboolean inward)
{
	if (!EditorUI_CanExtrudeFace () || EditorUI_DragInProgress ()) return;
	editor_face_move_t moves[EDITOR3D_MAX_SELECTED_FACES];
	int wanted = 0, done = 0;
	for (int i = 0; i < ui.selected_face_count; ++i)
	{
		const int sector = ui.selected_faces[i].sector, face = ui.selected_faces[i].face;
		int n = ui.api.sector_source_face_vertices (ui.api.context, sector, face, NULL, 0);
		if (n < 3 || n > EDITOR3D_MAX_FACE) continue;
		vec3_t verts[EDITOR3D_MAX_FACE], a, b, normal;
		if (ui.api.sector_source_face_vertices (ui.api.context, sector, face, verts, n) != n) continue;
		VectorSubtract (verts[1], verts[0], a); VectorSubtract (verts[2], verts[0], b);
		CrossProduct (a, b, normal);
		float length = sqrtf (DotProduct (normal, normal));
		if (length <= 0.0001f) continue;
		float step = ui.grid > 0 ? ui.grid : EDITOR_GRID_DEFAULT;
		VectorScale (normal, (inward ? -step : step) / length, moves[wanted].delta);
		moves[wanted].sector = sector; moves[wanted].face = face; ++wanted;
	}
	for (int i = 0; i < wanted; ++i)
		if (ui.api.sector_move_face (ui.api.context, moves[i].sector, moves[i].face, moves[i].delta)) ++done;
	if (!done) { EditorUI_SetStatus ("Could not extrude the selected faces"); return; }
	char message[96];
	q_snprintf (message, sizeof (message), "%s %d face%s", inward ? "Recessed" : "Extruded",
		done, done == 1 ? "" : "s");
	EditorUI_SetStatus (message);
}
static bool EditorUI_CanExtrudeFaceAction (void *user) { (void)user; return EditorUI_CanExtrudeFace (); }
static void EditorUI_ActExtrudeFace (void *user) { (void)user; EditorUI_ExtrudeFaces (false); }
static void EditorUI_ActRecessFace (void *user) { (void)user; EditorUI_ExtrudeFaces (true); }
/* Make the selected face's material the current one, to put it elsewhere. */
static bool EditorUI_CanPickMaterial (void *user)
{ (void)user; return EditorUI_FaceSelected (NULL) && ui.api.sector_face_material && ui.api.material_set_current; }
static void EditorUI_ActPickMaterial (void *user)
{
	(void)user;
	const char *name = ui.api.sector_face_material (ui.api.context, EditorUI_Selected (), ui.sector_face);
	if (!name || !ui.api.material_set_current (ui.api.context, name)) { EditorUI_SetStatus ("Could not read the face's material"); return; }
	char message[EDITOR_MATERIAL_NAME_MAX + 16]; q_snprintf (message, sizeof (message), "Material: %s", name);
	EditorUI_SetStatus (message);
}
/* The player start goes under the aim point, on the ground in perspective. */
static void EditorUI_ActPlaceSpawn (void *user)
{
	(void)user; vec3_t origin;
	if (!ui.api.place_spawn) return;
	int saved[2]; EditorUI_AimPlacement (saved);
	const int aim_x = ui.mouse_x, aim_y = ui.mouse_y;
	ui.mouse_x = saved[0]; ui.mouse_y = saved[1];
	if (ui.perspective)
	{
		if (!Editor3D_Ground (aim_x, aim_y, origin)) { EditorUI_SetStatus ("Aim toward the ground to place the player start"); return; }
		origin[0] = EditorUI_Snap (origin[0]); origin[1] = EditorUI_Snap (origin[1]); origin[2] = 32;
	}
	else
	{
		float x, y; EditorUI_ScreenToWorld (aim_x, aim_y, &x, &y);
		int h = EditorUI_HAxis (), v = EditorUI_VAxis (), depth = EditorUI_DepthAxis ();
		origin[h] = EditorUI_Snap (x); origin[v] = EditorUI_Snap (y);
		origin[depth] = ui.ortho_view == EDIT_ORTHO_TOP ? 32 : EditorUI_Snap (ui.center[depth]);
	}
	ui.api.place_spawn (ui.api.context, origin);
}

#define CTRL EDITOR_ACTION_CTRL
#define SHIFT EDITOR_ACTION_SHIFT
#define ARG(value) ((void *)(intptr_t)(value))
static editor_action_t editor_ui_actions[] = {
	{"file.new", "New", "File", {{'n', CTRL}}, EditorUI_CanNew, NULL, EditorUI_ActFileNew, NULL},
	{"file.open", "Open...", "File", {{'o', CTRL}}, EditorUI_CanOpen, NULL, EditorUI_ActFileOpen, NULL},
	{"file.save", "Save", "File", {{'s', CTRL}}, NULL, NULL, EditorUI_ActFileSave, NULL},
	{"file.save_as", "Save As...", "File", {{'s', CTRL | SHIFT}}, EditorUI_CanSaveAs, NULL, EditorUI_ActFileSaveAs, NULL},
	/* Recent maps: the labels are the map names, empty for unused slots. */
	{"recent.1", "", "File", {{0, 0}}, EditorUI_HasRecent, NULL, EditorUI_ActOpenRecent, ARG (0)},
	{"recent.2", "", "File", {{0, 0}}, EditorUI_HasRecent, NULL, EditorUI_ActOpenRecent, ARG (1)},
	{"recent.3", "", "File", {{0, 0}}, EditorUI_HasRecent, NULL, EditorUI_ActOpenRecent, ARG (2)},
	{"recent.4", "", "File", {{0, 0}}, EditorUI_HasRecent, NULL, EditorUI_ActOpenRecent, ARG (3)},
	{"edit.undo", "Undo", "Edit", {{'z', CTRL}}, NULL, NULL, EditorUI_ActSession, ARG (EDITOR_UI_UNDO)},
	{"edit.redo", "Redo", "Edit", {{'y', CTRL}, {'z', CTRL | SHIFT}}, NULL, NULL, EditorUI_ActSession, ARG (EDITOR_UI_REDO)},
	{"edit.duplicate", "Duplicate", "Edit", {{'d', CTRL}}, EditorUI_CanDuplicate, NULL, EditorUI_ActDuplicate, NULL},
	{"edit.delete", "Delete", "Edit", {{K_DEL, 0}}, NULL, NULL, EditorUI_ActDelete, NULL},
	{"edit.select_all", "Select All", "Edit", {{'a', CTRL}}, EditorUI_CanSelectAll, NULL, EditorUI_ActSelectAll, NULL},
	{"edit.select_none", "Select None", "Edit", {{'a', CTRL | SHIFT}}, EditorUI_CanSelectNone, NULL, EditorUI_ActSelectNone, NULL},
	{"edit.merge", "Merge Rooms", "Edit", {{'m', CTRL}}, EditorUI_CanMerge, NULL, EditorUI_ActMerge, NULL},
	{"edit.reference", "Make Referencable", "Edit", {{0, 0}}, EditorUI_CanReference, NULL, EditorUI_ActReference, NULL},
	{"edit.nudge_forward", "Move Along View Axis +", "Edit", {{K_PGUP, 0}}, NULL, NULL, EditorUI_ActNudge, ARG (1)},
	{"edit.nudge_back", "Move Along View Axis -", "Edit", {{K_PGDN, 0}}, NULL, NULL, EditorUI_ActNudge, ARG (-1)},
	{"edit.extend", "Extend Along View Axis", "Edit", {{K_PGUP, SHIFT}}, NULL, NULL, EditorUI_ActResize, ARG (1)},
	{"edit.shorten", "Shorten Along View Axis", "Edit", {{K_PGDN, SHIFT}}, NULL, NULL, EditorUI_ActResize, ARG (-1)},
	{"view.perspective", "3D View", "View", {{'4', 0}}, NULL, EditorUI_ViewIs, EditorUI_ActView, ARG (EDITOR_VIEW_PERSPECTIVE)},
	{"view.top", "Top View", "View", {{'1', 0}}, NULL, EditorUI_ViewIs, EditorUI_ActView, ARG (EDITOR_VIEW_TOP)},
	{"view.front", "Front View", "View", {{'2', 0}}, NULL, EditorUI_ViewIs, EditorUI_ActView, ARG (EDITOR_VIEW_FRONT)},
	{"view.right", "Right View", "View", {{'3', 0}}, NULL, EditorUI_ViewIs, EditorUI_ActView, ARG (EDITOR_VIEW_RIGHT)},
	{"view.next", "Next View", "View", {{K_TAB, 0}}, NULL, NULL, EditorUI_ActNextView, NULL},
	{"view.grid_smaller", "Smaller Grid", "View", {{'[', 0}}, EditorUI_CanGrid, NULL, EditorUI_ActGrid, ARG (-1)},
	{"view.grid_larger", "Larger Grid", "View", {{']', 0}}, EditorUI_CanGrid, NULL, EditorUI_ActGrid, ARG (1)},
	{"view.materials", "Show Materials in 3D", "View", {{0}}, EditorUI_IsSectorDocument, EditorUI_ShowsMaterials, EditorUI_ActShowMaterials, NULL},
	{"view.inspector", "Properties Inspector", "View", {{'i', 0}}, NULL, EditorUI_InspectorOpen, EditorUI_ActInspector, NULL},
	{"view.screenshot", "Save Screenshot", "View", {{K_F12, 0}}, NULL, NULL, EditorUI_ActSession, ARG (EDITOR_UI_SCREENSHOT)},
	{"tool.select", "Select Tool", "Tools", {{0, 0}}, EditorUI_IsSectorDocument, EditorUI_SelectToolActive, EditorUI_ActSelectTool, NULL},
	{"tool.box", "Box Tool", "Tools", {{'b', 0}}, EditorUI_IsSectorDocument, EditorUI_BoxToolChecked, EditorUI_ActBoxTool, NULL},
	{"tool.face", "Face Tool", "Tools", {{'f', 0}}, EditorUI_ModeAvailable, EditorUI_ModeIs, EditorUI_ActMode, ARG (EDIT_SECTOR_FACE)},
	{"tool.vertex", "Vertex Tool", "Tools", {{'v', 0}}, EditorUI_ModeAvailable, EditorUI_ModeIs, EditorUI_ActMode, ARG (EDIT_SECTOR_VERTEX)},
	{"tool.merge_vertices", "Merge Vertices", "Tools", {{'m', SHIFT}}, EditorUI_CanMergeVertices, NULL, EditorUI_ActMergeVertices, NULL},
	{"tool.edge", "Edge Tool", "Tools", {{'j', 0}}, EditorUI_ModeAvailable, EditorUI_ModeIs, EditorUI_ActMode, ARG (EDIT_SECTOR_EDGE)},
	{"edge.sharp", "Mark Edge Sharp", "Tools", {{'j', SHIFT}}, EditorUI_CanMarkEdgeSharp, NULL, EditorUI_ActMarkEdgeSharp, NULL},
	{"tool.knife", "Knife Tool", "Tools", {{'k', 0}}, EditorUI_ModeAvailable, EditorUI_ModeIs, EditorUI_ActMode, ARG (EDIT_SECTOR_KNIFE)},
	{"face.link", "Link Portal", "Tools", {{'l', 0}}, EditorUI_FaceSelected, NULL, EditorUI_ActLinkPortal, NULL},
	{"face.unlink", "Unlink Portal", "Tools", {{'u', 0}}, EditorUI_FaceSelected, NULL, EditorUI_ActUnlinkPortal, NULL},
	{"face.material", "Apply Material", "Tools", {{'t', 0}}, EditorUI_CanApplyMaterialAction, NULL, EditorUI_ActApplyMaterial, NULL},
	{"face.pick_material", "Pick Material From Face", "Tools", {{'t', SHIFT}}, EditorUI_CanPickMaterial, NULL, EditorUI_ActPickMaterial, NULL},
	{"face.align", "Face Alignment...", "Tools", {{'t', CTRL}}, EditorUI_CanAlignFaceAction, NULL, EditorUI_ActAlignFace, NULL},
	{"face.fit", "Fit Material to Face", "Tools", {{'t', CTRL | SHIFT}}, EditorUI_CanFitFaceAction, NULL, EditorUI_ActFitFace, NULL},
	{"face.extrude", "Extrude Faces", "Tools", {{'x', 0}}, EditorUI_CanExtrudeFaceAction, NULL, EditorUI_ActExtrudeFace, NULL},
	{"face.recess", "Recess Faces", "Tools", {{'x', SHIFT}}, EditorUI_CanExtrudeFaceAction, NULL, EditorUI_ActRecessFace, NULL},
	{"material.browse", "Materials...", "Tools", {{'m', 0}}, EditorUI_CanBrowseMaterials, NULL, EditorUI_ActBrowseMaterials, NULL},
	{"sector.cycle_type", "Cycle Sector Type", "Tools", {{'o', 0}}, EditorUI_IsSectorDocument, NULL, EditorUI_ActCycleType, NULL},
	{"create.type", "Cycle Created Type", "Create", {{'g', 0}}, EditorUI_IsSectorDocument, NULL, EditorUI_ActCreateType, NULL},
	{"create.light", "Light", "Create", {{'h', 0}}, NULL, NULL, EditorUI_ActCreateLight, NULL},
	{"create.spawn", "Player Start", "Create", {{'p', 0}}, NULL, NULL, EditorUI_ActPlaceSpawn, NULL},
	{"create.node", "Node", "Create", {{'n', 0}}, NULL, NULL, EditorUI_ActCreateNode, NULL},
	{"map.play", "Play", "Map", {{'p', CTRL}, {K_F9, 0}}, NULL, NULL, EditorUI_ActSession, ARG (EDITOR_UI_PLAY)},
	{"help.palette", "Command Palette...", "Help", {{'p', CTRL | SHIFT}}, NULL, NULL, EditorUI_ActPalette, NULL},
	{"help.shortcuts", "Keyboard Shortcuts", "Help", {{K_F1, 0}}, NULL, NULL, EditorUI_ActShortcuts, NULL},
};
#undef CTRL
#undef SHIFT
#undef ARG
/* A failure here is a mistake in the table above, such as two actions with
 * one shortcut. Say so in the status line rather than drop it silently. */
static void EditorUI_RegisterActions (void)
{
	for (size_t i = 0; i < countof (editor_ui_actions); ++i)
	{
		if (!strncmp (editor_ui_actions[i].id, "recent.", 7)) editor_ui_actions[i].label = EditorDialogs_RecentLabel ((int)(intptr_t)editor_ui_actions[i].user);
		if (!EditorActions_Register (&editor_ui_actions[i]))
		{
			char message[160]; q_snprintf (message, sizeof (message), "Editor action %s could not be registered", editor_ui_actions[i].id);
			EditorUI_SetStatus (message);
		}
	}
}
static const char *EditorUI_KeyName (int key)
{
	return key == K_TAB ? "Tab" : key == K_DEL ? "Del" : key == K_F9 ? "F9" : key == K_F1 ? "F1" : key == K_F12 ? "F12" :
		key == K_PGUP ? "PgUp" : key == K_PGDN ? "PgDn" : NULL;
}
size_t EditorUI_FormatShortcut (const editor_action_t *action, int index, char *out, size_t size)
{
	return EditorActions_FormatShortcut (action, index, EditorUI_KeyName, out, size);
}

qboolean EditorUI_KeyEvent (int key, qboolean down)
{
	if (!ui.active) return false;
	EditorUI_Update ();
	if (down && key != K_CTRL && key != K_SHIFT) ui.message[0] = 0;
	if (key == K_CTRL) { ui.ctrl = down; return true; }
	if (key == K_SHIFT) { ui.shift = down; return true; }
	if ((key == K_MOUSE1 || key == K_MOUSE2 || key == K_MOUSE3) && (ui.drag == EDIT_DRAG_NONE || !down) &&
		EditorControls_MouseButton (key == K_MOUSE1 ? 1 : key == K_MOUSE2 ? 2 : 3, down, ui.mouse_x, ui.mouse_y)) return true;
	if (down && (key == K_MWHEELUP || key == K_MWHEELDOWN) &&
		EditorControls_Scroll (ui.mouse_x, ui.mouse_y, key == K_MWHEELUP ? -48 : 48)) return true;
	/* A screenshot is the one command that must work with a menu or dialog
	 * open, since that is often what it is a picture of. */
	if (down && EditorControls_BlocksEditor ())
	{
		const editor_action_t *action = EditorActions_ForKey (key, (ui.ctrl ? EDITOR_ACTION_CTRL : 0) | (ui.shift ? EDITOR_ACTION_SHIFT : 0));
		if (action && action->run == EditorUI_ActSession && action->user == (void *)(intptr_t)EDITOR_UI_SCREENSHOT)
		{ EditorActions_Run (action); return true; }
	}
	if (EditorControls_Key (key, down, ui.ctrl, ui.shift)) return true;
	if (down)
	{
		const editor_action_t *action = EditorActions_ForKey (key, (ui.ctrl ? EDITOR_ACTION_CTRL : 0) | (ui.shift ? EDITOR_ACTION_SHIFT : 0));
		/* A bound key belongs to its action even while the action is unavailable. */
		if (action) { ui.shortcut_dispatch = true; EditorActions_Run (action); ui.shortcut_dispatch = false; return true; }
	}
	if (ui.perspective)
		return Editor3D_KeyEvent (key, down);
	if (key == K_MOUSE2 || key == K_MOUSE3)
	{
		if (down && ui.drag == EDIT_DRAG_NONE && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
		{ ui.drag = EDIT_DRAG_PAN; ui.context_x = ui.mouse_x; ui.context_y = ui.mouse_y; }
		else if (!down && ui.drag == EDIT_DRAG_PAN)
		{
			ui.drag = EDIT_DRAG_NONE;
			if (key == K_MOUSE2) EditorUI_ContextClick ();
		}
		return true;
	}
	if ((key == K_MWHEELUP || key == K_MWHEELDOWN) && down && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
	{
		float before_x, before_y, after_x, after_y;
		EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &before_x, &before_y);
		ui.zoom = CLAMP (EDITOR_MIN_ZOOM, ui.zoom * (key == K_MWHEELUP ? 1.25f : 0.8f), EDITOR_MAX_ZOOM);
		EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &after_x, &after_y);
		ui.center[EditorUI_HAxis ()] += before_x - after_x; ui.center[EditorUI_VAxis ()] += before_y - after_y;
		return true;
	}
	if (key == K_MOUSE1)
	{
		int h = EditorUI_HAxis (), v = EditorUI_VAxis (), depth = EditorUI_DepthAxis ();
		if (down && ui.drag == EDIT_DRAG_NONE && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
		{
			const qboolean creating = EditorUI_Creating ();
			/* Ctrl is for choosing what is selected, also underneath an arrow. */
			const int arrow = creating || ui.ctrl ? -1 : EditorUI_GizmoAxisAt (ui.mouse_x, ui.mouse_y);
			if (arrow >= 0) { EditorUI_BeginGizmo (arrow); return true; }
			vec3_t light = {0,0,0}; int point = creating ? -1 : EditorUI_PickPoint (ui.mouse_x, ui.mouse_y, light);
			const int node = creating ? -1 : EditorUI_PickNode2D (ui.mouse_x, ui.mouse_y, point >= 0 && ui.api.point_select ? light : NULL);
			if (node >= 0) { EditorUI_PressNode (node); return true; }
			if (!ui.ctrl) EditorNodeInspector_Select (EDITOR_NODE_NONE);
			if (point >= 0 && ui.api.point_select)
			{
				const qboolean toggled = EditorUI_PressItem ((editor_item_t){EDITOR_ITEM_POINT, point});
				EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
				if (toggled) return true;
				ui.drag_index = point; ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y;
				EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &ui.anchor_x, &ui.anchor_y);
				VectorCopy (light, ui.point_original); VectorCopy (light, ui.point_preview);
				ui.point_revision = ui.api.sector_revision ? ui.api.sector_revision (ui.api.context) : 0;
				ui.drag = EDIT_DRAG_POINT; return true;
			}
			if (!creating && EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VERTEX)
			{
				int vertex = -1; vec3_t position = {0, 0, 0};
				int sector = EditorUI_PickVertex (ui.mouse_x, ui.mouse_y, &vertex, position);
				if (sector >= 0)
				{
					if (ui.ctrl) { EditorUI_ToggleVertex (sector, vertex); EditorUI_ClearFaceSelection (); return true; }
					EditorUI_SelectVertexOnly (sector, vertex); EditorUI_ClearFaceSelection ();
					ui.drag_index = sector; ui.sector_vertex = vertex;
					ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y; ui.vertex_dragged = ui.vertex_snap = false;
					EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &ui.anchor_x, &ui.anchor_y);
					VectorCopy (position, ui.vertex_origin); VectorCopy (position, ui.vertex_preview);
					ui.drag = EDIT_DRAG_VERTEX; return true;
				}
			}
			float x, y, hx, hy;
			EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &x, &y);
			ui.anchor_x = EditorUI_Snap (x); ui.anchor_y = EditorUI_Snap (y);
			ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y;
			int hit = creating ? -1 : EditorUI_Pick (x, y), old_selected = EditorUI_Selected ();
			const qboolean whole = !EditorUI_SectorMode () || ui.sector_mode == EDIT_SECTOR_VOLUME;
			/* The resize handle belongs to a volume selected on its own. */
			if (EditorUI_SelectionCount () != 1) old_selected = -1;
			ui.drag_index = hit; ui.drag_group = false;
			if (whole && hit >= 0) { if (EditorUI_PressItem ((editor_item_t){EDITOR_ITEM_VOLUME, hit})) return true; }
			else if (whole && !creating && EditorUI_CanMarquee ())
			{
				/* Empty space: a selection box, from the exact place pressed. */
				ui.anchor_x = x; ui.anchor_y = y; ui.marquee_add = ui.ctrl;
				ui.drag = EDIT_DRAG_MARQUEE; return true;
			}
			else if (ui.api.select) ui.api.select (ui.api.context, hit);
			if (hit >= 0 && ui.api.brush_bounds && ui.api.brush_bounds (ui.api.context, hit, ui.original_mins, ui.original_maxs))
			{
				VectorCopy (ui.original_mins, ui.preview_mins); VectorCopy (ui.original_maxs, ui.preview_maxs);
				EditorUI_WorldToScreen (ui.original_maxs[h], ui.original_mins[v], &hx, &hy);
				ui.drag = (!EditorUI_SectorMode () || ui.sector_mode == EDIT_SECTOR_VOLUME) && hit == old_selected &&
					fabsf (hx - ui.mouse_x) <= 10 && fabsf (hy - ui.mouse_y) <= 10 ? EDIT_DRAG_RESIZE : EDIT_DRAG_MOVE;
				if (ui.drag == EDIT_DRAG_MOVE) { ui.anchor_x = x; ui.anchor_y = y; }
			}
			else
			{
				ui.preview_mins[h] = ui.preview_maxs[h] = ui.anchor_x;
				ui.preview_mins[v] = ui.preview_maxs[v] = ui.anchor_y;
				if (ui.ortho_view == EDIT_ORTHO_TOP)
				{ ui.preview_mins[depth] = EditorUI_SectorMode () ? 0 : -64; ui.preview_maxs[depth] = EditorUI_SectorMode () ? 128 : 64; }
				else
				{
					vec3_t mins, maxs;
					float middle = old_selected >= 0 && ui.api.brush_bounds && ui.api.brush_bounds (ui.api.context, old_selected, mins, maxs) ?
						(mins[depth] + maxs[depth]) * 0.5f : ui.center[depth];
					middle = EditorUI_Snap (middle);
					ui.preview_mins[depth] = middle - 64; ui.preview_maxs[depth] = middle + 64;
				}
				ui.drag = EDIT_DRAG_CREATE;
			}
		}
		else if (!down && ui.drag != EDIT_DRAG_NONE && ui.drag != EDIT_DRAG_PAN)
		{
			EditorUI_UpdateDrag ();
			if (ui.drag == EDIT_DRAG_NODE) EditorUI_FinishNodeDrag ();
			else if (EditorUI_FinishGroupMove ()) { /* the whole selection moved, or the press was a click */ }
			else if (ui.drag == EDIT_DRAG_MARQUEE) EditorUI_FinishMarquee ();
			else if (ui.drag == EDIT_DRAG_GIZMO) EditorUI_FinishGizmo ();
			else if (ui.drag == EDIT_DRAG_POINT && ui.api.point_set_origin && memcmp (ui.point_original, ui.point_preview, sizeof (vec3_t)))
				ui.api.point_set_origin (ui.api.context, ui.drag_index, ui.point_preview);
			else if (ui.drag == EDIT_DRAG_VERTEX &&
				(memcmp (ui.vertex_origin, ui.vertex_preview, sizeof (vec3_t)) || (ui.vertex_snap && ui.api.sector_merge_vertex)) &&
				(ui.api.sector_set_vertex || (ui.vertex_snap && ui.api.sector_merge_vertex)))
			{
				char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
				qboolean ok = ui.vertex_snap && ui.api.sector_merge_vertex ?
					ui.api.sector_merge_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, ui.vertex_snap_sector, ui.vertex_snap_vertex) :
					ui.api.sector_set_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, ui.vertex_preview);
				if (!ok) EditorUI_FallbackError (old_status, "Vertex move rejected; it must preserve valid sectors and portals");
				else { EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection (); EditorUI_ClearPendingPortal (); }
			}
			else if (ui.drag == EDIT_DRAG_CREATE && ui.preview_maxs[h] > ui.preview_mins[h] && ui.preview_maxs[v] > ui.preview_mins[v])
				EditorUI_Create (ui.preview_mins, ui.preview_maxs);
			else if ((ui.drag == EDIT_DRAG_MOVE || ui.drag == EDIT_DRAG_RESIZE) && ui.api.set_bounds &&
				(memcmp (ui.preview_mins, ui.original_mins, sizeof (vec3_t)) || memcmp (ui.preview_maxs, ui.original_maxs, sizeof (vec3_t))))
				ui.api.set_bounds (ui.api.context, ui.drag_index, ui.preview_mins, ui.preview_maxs);
			ui.drag = EDIT_DRAG_NONE;
			ui.vertex_snap = false;
		}
		return true;
	}
	return true;
}

/* Clamp every rectangle to the viewport because Draw_Fill has no scissor. */
static void EditorUI_FillClipped (cb_context_t *cbx, float x, float y, float w, float h, int color, float alpha)
{
	float right = q_min (EditorUI_Right (), x + w), bottom = q_min (EditorUI_Bottom (), y + h);
	x = q_max (EditorUI_Left (), x); y = q_max (EditorUI_Top (), y);
	if (right > x && bottom > y) Draw_Fill (cbx, x, y, right - x, bottom - y, color, alpha);
}
static void EditorUI_DrawBox (cb_context_t *cbx, const vec3_t mins, const vec3_t maxs, qboolean selected)
{
	int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	float left, top, right, bottom;
	EditorUI_WorldToScreen (mins[h], maxs[v], &left, &top);
	EditorUI_WorldToScreen (maxs[h], mins[v], &right, &bottom);
	int color = selected ? 111 : 152;
	EditorUI_FillClipped (cbx, left, top, right - left, bottom - top, color, selected ? 0.24f : 0.12f);
	EditorUI_FillClipped (cbx, left, top, right - left, 2, color, 1);
	EditorUI_FillClipped (cbx, left, bottom - 2, right - left, 2, color, 1);
	EditorUI_FillClipped (cbx, left, top, 2, bottom - top, color, 1);
	EditorUI_FillClipped (cbx, right - 2, top, 2, bottom - top, color, 1);
	if (selected) EditorUI_FillClipped (cbx, right - 5, bottom - 5, 10, 10, color, 1);
}
/* With a grid finer than 64 units, every 64th unit is drawn stronger, so
 * that the size of the grid can be read off the view. */
static float EditorUI_GridLineAlpha (float position, float step)
{
	return step < 64 && fmodf (fabsf (position), 64) == 0 ? 0.5f : 0.28f;
}
/* A solid outline for a box that takes what it encloses, a dashed one for a
 * box that takes what it touches. */
static void EditorUI_DrawMarquee (cb_context_t *cbx)
{
	float mins[2], maxs[2], left, top, right, bottom; qboolean touching;
	if (!EditorUI_Marquee (mins, maxs, &touching)) return;
	EditorUI_WorldToScreen (mins[0], maxs[1], &left, &top); EditorUI_WorldToScreen (maxs[0], mins[1], &right, &bottom);
	left = floorf (left); top = floorf (top); right = floorf (right); bottom = floorf (bottom);
	EditorUI_FillClipped (cbx, left, top, right - left, bottom - top, 15, 0.08f);
	const float dash = touching ? 6 : q_max (right - left, bottom - top) + 1, gap = touching ? 4 : 0;
	for (float x = left; x < right; x += dash + gap)
	{
		EditorUI_FillClipped (cbx, x, top, q_min (dash, right - x), 1, 15, 1);
		EditorUI_FillClipped (cbx, x, bottom - 1, q_min (dash, right - x), 1, 15, 1);
	}
	for (float y = top; y < bottom; y += dash + gap)
	{
		EditorUI_FillClipped (cbx, left, y, 1, q_min (dash, bottom - y), 15, 1);
		EditorUI_FillClipped (cbx, right - 1, y, 1, q_min (dash, bottom - y), 15, 1);
	}
}
static void EditorUI_DrawTopLine (cb_context_t *cbx, float x0, float y0, float x1, float y1, int color)
{
	float dx = x1 - x0, dy = y1 - y0, length = sqrtf (dx * dx + dy * dy);
	if (length < 0.01f) return;
	float nx = -dy / length, ny = dx / length;
	float a[EDITOR3D_MAX_CLIPPED][3] = {{x0 + nx,y0 + ny,1},{x1 + nx,y1 + ny,1},{x1 - nx,y1 - ny,1},{x0 - nx,y0 - ny,1}};
	float b[EDITOR3D_MAX_CLIPPED][3];
	int n = Editor3D_Clip2D (a, 4, b, 0, EditorUI_Left (), true); if (n < 3) return;
	n = Editor3D_Clip2D (b, n, a, 0, EditorUI_Right (), false); if (n < 3) return;
	n = Editor3D_Clip2D (a, n, b, 1, EditorUI_Top (), true); if (n < 3) return;
	n = Editor3D_Clip2D (b, n, a, 1, EditorUI_Bottom (), false); if (n < 3) return;
	Draw_EditorPolygonDepth (cbx, (const float (*)[3])a, n, color, 1, false);
}
static void EditorUI_DrawOrthoVertices (cb_context_t *cbx, int sector)
{
	if (sector < 0 || !ui.api.sector_vertex_count || !ui.api.sector_vertex) return;
	int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	int count = ui.api.sector_vertex_count (ui.api.context, sector);
	for (int i = 0; i < count; ++i)
	{
		vec3_t point; float x, y;
		if (!ui.api.sector_vertex (ui.api.context, sector, i, point)) continue;
		if (EditorUI_VertexMovesWithDrag (sector, i)) VectorCopy (ui.vertex_preview, point);
		EditorUI_WorldToScreen (point[h], point[v], &x, &y);
		const int color = EditorUI_VertexChosen (sector, i) ? 111 : 15;
		EditorUI_DrawTopLine (cbx, x - 4, y, x + 4, y, color);
		EditorUI_DrawTopLine (cbx, x, y - 4, x, y + 4, color);
	}
	/* Chosen vertices in other sectors stay visible while the selected
	 * sector shows only its own. */
	for (int i = 0; i < ui.selected_vertex_count; ++i)
	{
		const editor_vertex_ref_t *pick = &ui.selected_vertices[i];
		vec3_t point; float x, y;
		if (pick->sector == sector || !ui.api.sector_vertex (ui.api.context, pick->sector, pick->vertex, point)) continue;
		EditorUI_WorldToScreen (point[h], point[v], &x, &y);
		EditorUI_DrawTopLine (cbx, x - 4, y, x + 4, y, 111);
		EditorUI_DrawTopLine (cbx, x, y - 4, x, y + 4, 111);
	}
}
/* The outlines of adjacent portal fragments describe one opening. Cache the
 * source edges by document revision, rather than comparing every face pair
 * on every frame. The underlying editable faces are never changed. */
typedef struct { double first, last; } editor_edge_range_t;
typedef struct
{
	int face, vertex, peer;
	vec3_t a, b;
	double normal[3];
	editor_edge_range_t *ranges;
	int nranges;
	qboolean resolved;
} editor_portal_edge_t;
typedef struct
{
	editor_portal_edge_t *edges, **order;
	int *offsets, faces;
	size_t count;
	qboolean built;
} editor_portal_sector_t;
static struct
{
	editor_portal_sector_t *sectors;
	int count;
	uint64_t revision;
	void *context;
} portal_edge_cache;

static void EditorUI_ClearPortalEdges (void)
{
	for (int i = 0; i < portal_edge_cache.count; ++i)
	{
		for (size_t j = 0; j < portal_edge_cache.sectors[i].count; ++j)
			free (portal_edge_cache.sectors[i].edges[j].ranges);
		free (portal_edge_cache.sectors[i].edges);
		free (portal_edge_cache.sectors[i].order);
		free (portal_edge_cache.sectors[i].offsets);
	}
	free (portal_edge_cache.sectors);
	memset (&portal_edge_cache, 0, sizeof (portal_edge_cache));
}
static void EditorUI_PreparePortalEdges (void)
{
	if (!EditorUI_SectorMode () || !ui.api.sector_face_portal_peer || !ui.api.sector_face_id || !ui.api.sector_source_face_vertices)
	{
		EditorUI_ClearPortalEdges ();
		return;
	}
	int count = ui.api.brush_count ? ui.api.brush_count (ui.api.context) : 0;
	uint64_t revision = ui.api.sector_revision ? ui.api.sector_revision (ui.api.context) : 0;
	if (count < 0 || count > 65536) count = 0;
	if (!ui.api.sector_revision || portal_edge_cache.count != count ||
		portal_edge_cache.context != ui.api.context || portal_edge_cache.revision != revision)
		EditorUI_ClearPortalEdges ();
	if (!portal_edge_cache.sectors && count)
	{
		portal_edge_cache.sectors = calloc ((size_t)count, sizeof (*portal_edge_cache.sectors));
		if (!portal_edge_cache.sectors) return;
		portal_edge_cache.count = count;
		portal_edge_cache.context = ui.api.context;
		portal_edge_cache.revision = revision;
	}
}
static int EditorUI_PortalEdgeOrder (const void *a, const void *b)
{
	const editor_portal_edge_t *x = *(editor_portal_edge_t *const *)a, *y = *(editor_portal_edge_t *const *)b;
	return (x->peer > y->peer) - (x->peer < y->peer);
}
static editor_portal_sector_t *EditorUI_PortalEdges (int sector)
{
	if (!ui.api.sector_face_portal_peer || !ui.api.sector_face_id || !ui.api.sector_source_face_vertices ||
		!ui.api.brush_face_count || sector < 0 || sector >= portal_edge_cache.count) return NULL;
	editor_portal_sector_t *cache = &portal_edge_cache.sectors[sector];
	if (cache->built) return cache;
	cache->built = true;
	int faces = ui.api.brush_face_count (ui.api.context, sector);
	if (faces <= 0 || faces > 131072) return cache;
	cache->offsets = malloc ((size_t)faces * sizeof (*cache->offsets));
	qboolean *seen = calloc ((size_t)faces, sizeof (*seen));
	if (!cache->offsets || !seen) { free (seen); free (cache->offsets); cache->offsets = NULL; return cache; }
	cache->faces = faces;
	for (int i = 0; i < faces; ++i) cache->offsets[i] = -1;
	size_t capacity = 0;
	for (int i = 0; i < faces; ++i)
	{
		int face = ui.api.sector_face_id (ui.api.context, sector, i);
		if (face < 0 || face >= faces || seen[face]) continue;
		seen[face] = true;
		int peer = ui.api.sector_face_portal_peer (ui.api.context, sector, face);
		if (peer < 0) continue;
		int n = ui.api.sector_source_face_vertices (ui.api.context, sector, face, NULL, 0);
		if (n < 3 || n > 65536 || cache->count + (size_t)n > 65536) continue;
		vec3_t *v = malloc ((size_t)n * sizeof (*v));
		if (!v) continue;
		if (ui.api.sector_source_face_vertices (ui.api.context, sector, face, v, n) != n) { free (v); continue; }
		double normal[3] = {0,0,0};
		for (int j = 1; j + 1 < n; ++j)
		{
			double a[3], b[3];
			for (int k = 0; k < 3; ++k) { a[k] = (double)v[j][k]-v[0][k]; b[k] = (double)v[j+1][k]-v[0][k]; }
			normal[0] += a[1]*b[2]-a[2]*b[1]; normal[1] += a[2]*b[0]-a[0]*b[2]; normal[2] += a[0]*b[1]-a[1]*b[0];
		}
		double length = sqrt (normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
		if (length < 1e-10) { free (v); continue; }
		for (int k = 0; k < 3; ++k) normal[k] /= length;
		if (cache->count + (size_t)n > capacity)
		{
			size_t next = q_max (capacity ? capacity * 2 : 32, cache->count + (size_t)n);
			if (next > 65536) next = 65536;
			void *p = realloc (cache->edges, next * sizeof (*cache->edges));
			if (!p) { free (v); break; }
			cache->edges = p; capacity = next;
		}
		cache->offsets[face] = (int)cache->count;
		for (int j = 0; j < n; ++j)
		{
			editor_portal_edge_t *edge = &cache->edges[cache->count++];
			edge->face = face; edge->vertex = j; edge->peer = peer;
			edge->ranges = NULL; edge->nranges = 0; edge->resolved = false;
			VectorCopy (v[j], edge->a); VectorCopy (v[(j+1)%n], edge->b);
			memcpy (edge->normal, normal, sizeof (normal));
		}
		free (v);
	}
	free (seen);
	if (!cache->count) return cache;
	cache->order = malloc (cache->count * sizeof (*cache->order));
	if (!cache->order) return cache;
	for (size_t i = 0; i < cache->count; ++i) cache->order[i] = &cache->edges[i];
	qsort (cache->order, cache->count, sizeof (*cache->order), EditorUI_PortalEdgeOrder);
	return cache;
}
static int EditorUI_RangeOrder (const void *a, const void *b)
{
	const editor_edge_range_t *x = a, *y = b;
	return (x->first > y->first) - (x->first < y->first);
}
static int EditorUI_CachePortalRanges (editor_portal_edge_t *edge, editor_edge_range_t *ranges, int count)
{
	if (count && !(count == 1 && ranges[0].first == 0 && ranges[0].last == 1))
	{
		edge->ranges = malloc ((size_t)count * sizeof (*edge->ranges));
		if (!edge->ranges) return count;
		memcpy (edge->ranges, ranges, (size_t)count * sizeof (*ranges));
	}
	edge->nranges = count; edge->resolved = true; return count;
}
/* Return the parts of an edge which are not shared by another coplanar
 * portal face leading to the same sector. Partial overlaps are split rather
 * than hiding the entire edge. */
static int EditorUI_PortalEdgeRanges (int sector, int face, int vertex, editor_edge_range_t out[129])
{
	out[0] = (editor_edge_range_t){0,1};
	editor_portal_sector_t *cache = EditorUI_PortalEdges (sector);
	if (!cache || !cache->order || !cache->offsets || face < 0 || face >= cache->faces ||
		cache->offsets[face] < 0) return 1;
	size_t index = (size_t)cache->offsets[face] + (size_t)vertex;
	if (index >= cache->count || cache->edges[index].face != face || cache->edges[index].vertex != vertex) return 1;
	editor_portal_edge_t *edge = &cache->edges[index];
	if (edge->resolved)
	{
		if (edge->ranges) memcpy (out, edge->ranges, (size_t)edge->nranges * sizeof (*out));
		return edge->nranges;
	}
	size_t low = 0, high = cache->count;
	while (low < high) { size_t m=(low+high)/2; if (cache->order[m]->peer < edge->peer) low=m+1; else high=m; }
	size_t first = low; high = cache->count;
	while (low < high) { size_t m=(low+high)/2; if (cache->order[m]->peer <= edge->peer) low=m+1; else high=m; }
	if (low-first > 512) return EditorUI_CachePortalRanges (edge, out, 1); /* bounded fallback */
	double d[3], len = 0, scale = 1;
	for (int k=0;k<3;++k) { d[k]=(double)edge->b[k]-edge->a[k]; len+=d[k]*d[k]; scale=fmax(scale,fmax(fabs(edge->a[k]),fabs(edge->b[k]))); }
	if (len < 1e-12) return EditorUI_CachePortalRanges (edge, out, 1);
	/* Source coordinates are converted to floats for the viewport. Allow
	 * roughly half a float ulp of projection error without treating nearby
	 * distinct edges as the same line at large world coordinates. */
	double epsilon = 1e-5 + 0.55 * FLT_EPSILON * scale;
	editor_edge_range_t covered[128]; int ncovered = 0;
	for (size_t i=first;i<low;++i)
	{
		const editor_portal_edge_t *other=cache->order[i];
		if (other->face==face) continue;
		double dot=0, dir=0, t[2], residual[2]={0,0}; const float *points[2]={other->a,other->b};
		for (int k=0;k<3;++k) { dot+=edge->normal[k]*other->normal[k]; dir+=d[k]*((double)other->b[k]-other->a[k]); }
		/* Keep even shallow real folds visible. Normals are derived from the
		 * float viewport vertices, so allow a small angular rounding margin. */
		if (dot < 1.0 - 1e-9 || dir >= 0) continue;
		for (int p=0;p<2;++p)
		{
			double projection=0; for (int k=0;k<3;++k) projection+=((double)points[p][k]-edge->a[k])*d[k];
			t[p]=projection/len;
			for (int k=0;k<3;++k) { double x=(double)points[p][k]-edge->a[k]-t[p]*d[k]; residual[p]+=x*x; }
		}
		if (residual[0]>epsilon*epsilon || residual[1]>epsilon*epsilon) continue;
		double a=fmax(0,fmin(t[0],t[1])), b=fmin(1,fmax(t[0],t[1]));
		if (b-a<=1e-7) continue;
		if (ncovered==128) return EditorUI_CachePortalRanges (edge, out, 1);
		covered[ncovered++]=(editor_edge_range_t){a,b};
	}
	if (!ncovered) return EditorUI_CachePortalRanges (edge, out, 1);
	qsort(covered,(size_t)ncovered,sizeof(*covered),EditorUI_RangeOrder);
	int n=0; double cursor=0;
	for (int i=0;i<ncovered;++i)
	{
		if (covered[i].first>cursor+1e-7) out[n++]=(editor_edge_range_t){cursor,covered[i].first};
		cursor=fmax(cursor,covered[i].last);
	}
	if (cursor<1-1e-7) out[n++]=(editor_edge_range_t){cursor,1};
	return EditorUI_CachePortalRanges (edge, out, n);
}
static void EditorUI_DrawSectorTop (cb_context_t *cbx, int sector, qboolean selected)
{
	int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	if (!ui.api.brush_face_count || !ui.api.brush_face_vertices) return;
	int faces = ui.api.brush_face_count (ui.api.context, sector);
	qboolean *seen = ui.api.sector_face_id && ui.api.sector_source_face_vertices && faces > 0 ? calloc ((size_t)faces, sizeof (*seen)) : NULL;
	for (int face = 0; face < faces; ++face)
	{
		vec3_t fallback[EDITOR3D_MAX_FACE], *verts = fallback;
		int n = 0, source = -1;
		if (seen)
		{
			source = ui.api.sector_face_id (ui.api.context, sector, face);
			if (source >= 0 && source < faces)
			{
				if (seen[source]) continue;
				seen[source] = true;
				n = ui.api.sector_source_face_vertices (ui.api.context, sector, source, NULL, 0);
				if (n >= 3 && n <= 65536) verts = malloc ((size_t)n * sizeof (*verts));
				if (verts && verts != fallback && ui.api.sector_source_face_vertices (ui.api.context, sector, source, verts, n) != n)
				{ free (verts); verts = NULL; }
			}
		}
		if (verts == fallback) n = ui.api.brush_face_vertices (ui.api.context, sector, face, verts, EDITOR3D_MAX_FACE);
		if (!verts || n < 3 || (verts == fallback && n > EDITOR3D_MAX_FACE)) continue;
		vec3_t moved;
		if (EditorUI_MovesWithDrag (EDITOR_ITEM_VOLUME, sector) && EditorUI_MoveDelta (moved))
			for (int i = 0; i < n; ++i) for (int axis = 0; axis < 3; ++axis)
				verts[i][axis] += moved[axis];
		if (ui.drag == EDIT_DRAG_GIZMO && ui.sector_mode != EDIT_SECTOR_VOLUME)
			for (int i = 0; i < n; ++i) if (EditorUI_GizmoMovesVertex (sector, source, verts[i]))
				for (int axis = 0; axis < 3; ++axis) verts[i][axis] += ui.gizmo_delta[axis];
		if (ui.drag == EDIT_DRAG_RESIZE && sector == ui.drag_index)
			for (int i = 0; i < n; ++i) for (int axis = 0; axis < 3; ++axis)
			{
				float size = ui.original_maxs[axis] - ui.original_mins[axis];
				if (size > 0.0001f)
					verts[i][axis] = ui.preview_mins[axis] + (verts[i][axis] - ui.original_mins[axis]) *
						(ui.preview_maxs[axis] - ui.preview_mins[axis]) / size;
			}
		if (ui.drag == EDIT_DRAG_VERTEX)
			for (int i = 0; i < n; ++i)
				if (EditorUI_FaceVertexMovesWithDrag (sector, verts == fallback ? face : source, i, verts == fallback, verts[i]))
					VectorCopy (ui.vertex_preview, verts[i]);
		for (int i = 0; i < n; ++i)
		{
			editor_edge_range_t ranges[129] = {{0,1}};
			qboolean explicit_face = selected && (ui.sector_mode == EDIT_SECTOR_FACE || ui.sector_mode == EDIT_SECTOR_KNIFE) && source == ui.sector_face;
			qboolean deforming = ui.drag == EDIT_DRAG_VERTEX || (sector == ui.drag_index && (ui.drag == EDIT_DRAG_FACE || ui.drag == EDIT_DRAG_RESIZE));
			int nranges = !explicit_face && !deforming && verts != fallback && source >= 0 ?
				EditorUI_PortalEdgeRanges (sector, source, i, ranges) : 1;
			for (int r = 0; r < nranges; ++r)
			{
				float x0, y0, x1, y1;
				const float *a = verts[i], *b = verts[(i + 1) % n];
				EditorUI_WorldToScreen (a[h] + (b[h]-a[h])*ranges[r].first, a[v] + (b[v]-a[v])*ranges[r].first, &x0, &y0);
				EditorUI_WorldToScreen (a[h] + (b[h]-a[h])*ranges[r].last, a[v] + (b[v]-a[v])*ranges[r].last, &x1, &y1);
				EditorUI_DrawTopLine (cbx, x0, y0, x1, y1, selected ? 111 : EditorUI_Hovered (EDITOR_ITEM_VOLUME, sector) ? EDITOR_HOVER_COLOR : 152);
			}
		}
		if (verts != fallback) free (verts);
	}
	free (seen);
}
static editor_node_marker_t ui_nodes[EDITOR_NODE_MARKERS_MAX];
static int					ui_node_count;
static void EditorUI_NodeMarkerAt (const editor_node_marker_t *m, vec3_t origin, vec3_t pivot);
/* Each node with a Model: its model at the Transform, as a placed model is drawn. */
static void EditorUI_DrawNodeModels (cb_context_t *cbx, const editor_model_view_t *view)
{
	for (int i = 0; i < ui_node_count; ++i)
	{
		const editor_node_marker_t *m = &ui_nodes[i];
		if (!m->model[0]) continue;
		editor_map_model_t placement; memset (&placement, 0, sizeof (placement));
		q_strlcpy (placement.model, m->model, sizeof (placement.model));
		vec3_t origin, pivot; EditorUI_NodeMarkerAt (m, origin, pivot);
		for (unsigned a = 0; a < 3; ++a) { placement.origin[a] = origin[a]; placement.angles[a] = m->angles[a]; }
		placement.modelscale = 1; placement.automap_color = -1;
		EditorModelPreview_Draw (cbx, &placement, view);
	}
}
static void EditorUI_DrawModels (cb_context_t *cbx)
{
	editor_model_view_t view;
	if (ui.perspective)
	{
		vec3_t forward, right, up; Editor3D_Basis (forward, right, up);
		if (!EditorModelPreview_Perspective (&view, glwidth, glheight, (int)EditorUI_Left (), (int)EditorUI_Top (),
			(int)EditorUI_Right (), (int)EditorUI_Bottom (), ui.camera, forward, right, up, Editor3D_Focal ())) return;
	}
	else if (!EditorModelPreview_Ortho (&view, glwidth, glheight, (int)EditorUI_Left (), (int)EditorUI_Top (),
		(int)EditorUI_Right (), (int)EditorUI_Bottom (), ui.center, EditorUI_HAxis (), EditorUI_VAxis (), EditorUI_DepthAxis (), ui.zoom)) return;
	EditorUI_DrawNodeModels (cbx, &view);
	int points = ui.api.point_count && ui.api.point_model ? ui.api.point_count (ui.api.context) : 0;
	for (int i = 0; i < points; ++i)
	{
		editor_map_model_t placement;
		if (!ui.api.point_model (ui.api.context, i, &placement)) continue;
		vec3_t moved;
		if (ui.drag == EDIT_DRAG_POINT && ui.drag_index == i)
			for (unsigned a = 0; a < 3; ++a) placement.origin[a] = ui.point_preview[a];
		else if (EditorUI_MovesWithDrag (EDITOR_ITEM_POINT, i) && EditorUI_MoveDelta (moved))
			for (unsigned a = 0; a < 3; ++a) placement.origin[a] += moved[a];
		EditorModelPreview_Draw (cbx, &placement, &view);
	}
}

const char *EditorUI_GetStatus (void)
{
	const char *status = ui.active ? EditorUI_StatusText () : NULL;
	return status ? status : "";
}
void EditorUI_GetInfo (char *out, size_t size)
{
	if (!out || !size) return;
	*out = 0;
	if (!ui.active) return;
	const int selected = EditorUI_Selected (), count = ui.api.brush_count ? ui.api.brush_count (ui.api.context) : 0;
	const int type = EditorUI_SectorMode () && selected >= 0 && ui.api.sector_prop_type ? ui.api.sector_prop_type (ui.api.context, selected) : -1;
	if (ui.perspective && EditorUI_SectorMode ())
	{
		char link[48] = "", snap[48] = "";
		if (ui.portal_sector >= 0) q_snprintf (link, sizeof (link), "  LINK %d:%d", ui.portal_sector, ui.portal_face);
		if (ui.drag == EDIT_DRAG_VERTEX && ui.vertex_snap) q_snprintf (snap, sizeof (snap), "  SNAP %d:%d", ui.vertex_snap_sector, ui.vertex_snap_vertex);
		q_snprintf (out, size, "CAM %.0f %.0f %.0f  %s  GRID %.0f  SECTOR %d (%s)  FACE %d  VERTEX %d  CREATE %s%s%s",
			ui.camera[0], ui.camera[1], ui.camera[2], ui.sector_mode == EDIT_SECTOR_FACE ? "FACE" : ui.sector_mode == EDIT_SECTOR_VERTEX ? "VERTEX" : ui.sector_mode == EDIT_SECTOR_KNIFE ? "KNIFE" : "VOLUME",
			ui.grid, selected, type < 0 ? "-" : EditorUI_PropName (type), ui.sector_face, ui.sector_vertex, EditorUI_PropName (ui.create_prop_type), link, snap);
	}
	else if (ui.perspective)
		q_snprintf (out, size, "CAM %.0f %.0f %.0f   GRID %.0f   BRUSHES %d", ui.camera[0], ui.camera[1], ui.camera[2], ui.grid, count);
	else
	{
		const int h = EditorUI_HAxis (), v = EditorUI_VAxis (), depth = EditorUI_DepthAxis ();
		float mx, my; EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &mx, &my);
		if (EditorUI_SectorMode ())
			q_snprintf (out, size, "%s %.0f  %s %.0f  FOCUS %s %.0f  GRID %.0f  SECTORS %d  CREATE %s  SELECTED %s",
				EditorUI_AxisName (h), EditorUI_Snap (mx), EditorUI_AxisName (v), EditorUI_Snap (my), EditorUI_AxisName (depth), EditorUI_Snap (ui.center[depth]),
				ui.grid, count, EditorUI_PropName (ui.create_prop_type), type < 0 ? "-" : EditorUI_PropName (type));
		else
			q_snprintf (out, size, "%s %.0f  %s %.0f  FOCUS %s %.0f  GRID %.0f  ZOOM %.2f  BRUSHES %d", EditorUI_AxisName (h), EditorUI_Snap (mx),
				EditorUI_AxisName (v), EditorUI_Snap (my), EditorUI_AxisName (depth), EditorUI_Snap (ui.center[depth]), ui.grid, ui.zoom, count);
	}
	/* The material on the face chosen with the face tool. */
	if (EditorUI_FaceSelected (NULL) && ui.api.sector_face_material)
	{
		const char *material = ui.api.sector_face_material (ui.api.context, selected, ui.sector_face);
		const size_t length = strlen (out);
		if (material && length < size) q_snprintf (out + length, size - length, "  MAT %s", material);
	}
	const int point = EditorUI_PointSelected (), items = EditorUI_SelectionCount ();
	if (ui.drag == EDIT_DRAG_GIZMO)
	{
		const size_t length = strlen (out);
		if (length < size) q_snprintf (out + length, size - length, "  MOVE %s %+.0f", EditorUI_AxisName (ui.gizmo_axis), ui.gizmo_delta[ui.gizmo_axis]);
		return;
	}
	float box_mins[2], box_maxs[2]; qboolean touching;
	if (EditorUI_Marquee (box_mins, box_maxs, &touching))
	{
		const size_t length = strlen (out);
		if (length < size) q_snprintf (out + length, size - length, "  BOX %s", touching ? "TOUCHES" : "ENCLOSES");
		return;
	}
	const size_t used = strlen (out);
	if (items > 1) { if (used < size) q_snprintf (out + used, size - used, "  %d ITEMS", items); }
	else if (point >= 0)
	{
		editor_map_model_t model; qboolean is_model = ui.api.point_model && ui.api.point_model (ui.api.context, point, &model);
		if (used < size) q_snprintf (out + used, size - used, "  %s %d", is_model ? (model.character ? "CHARACTER" : "MODEL") : "LIGHT", point);
	}
}
/* The node document's panel, over the bottom left of the scene: the nodes and
 * the selected one's components. Nothing if the map has no nodes, or while
 * the shell shows the Hierarchy (a narrow window has none). */
static void EditorUI_DrawNodes (cb_context_t *cbx)
{
	if (EditorControls_NodePanelsShown ()) return; /* the Hierarchy and the Inspector show it */
	char		 lines[EDITOR_NODE_LINES][EDITOR_NODE_LINE_SIZE];
	const size_t count = EditorNodeInspector_Lines (lines, EDITOR_NODE_LINES);
	if (!count) return;
	const float scale = EditorUI_Scale (), step = (EDITOR_TEXT_EM + 3) * scale;
	const float x = EditorUI_Left () + 8 * scale, y = EditorUI_Bottom () - ((float)count + 1) * step;
	EditorUI_FillClipped (cbx, x - 4 * scale, y - 2 * scale, 440 * scale, (float)count * step + 6 * scale, 0, 0.6f);
	for (size_t i = 0; i < count; ++i)
		EditorUI_Text (cbx, x, y + (float)i * step, lines[i]);
}
void EditorUI_Draw (cb_context_t *cbx)
{
	if (!ui.active) return;
	EditorUI_RefreshShownSelection ();
	EditorUI_PreparePortalEdges ();
	if (ui.perspective) { Editor3D_Draw (cbx); EditorUI_DrawGizmo (cbx); EditorUI_DrawNodes (cbx); EditorControls_Draw (cbx); return; }
	const int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
	Draw_Fill (cbx, 0, 0, glwidth, glheight, 0, 1);
	const float top = EditorUI_Top (), bottom = EditorUI_Bottom (), view_left = EditorUI_Left (), view_right = EditorUI_Right ();
	EditorUI_FillClipped (cbx, view_left, top, view_right - view_left, bottom - top, 8, 1);
	Draw_EditorClearDepth (cbx);
	float step = ui.grid;
	while (step * ui.zoom < 12) step *= 2;
	float left, min_y, right, max_y;
	EditorUI_ScreenToWorld (view_left, bottom, &left, &min_y);
	EditorUI_ScreenToWorld (view_right, top, &right, &max_y);
	for (float x = floorf (left / step) * step; x <= right; x += step)
	{
		float sx; EditorUI_WorldToScreen (x, 0, &sx, NULL);
		EditorUI_FillClipped (cbx, floorf (sx), top, x == 0 ? 2 : 1, bottom - top, x == 0 ? 112 : 15, x == 0 ? 0.75f : EditorUI_GridLineAlpha (x, step));
	}
	for (float y = floorf (min_y / step) * step; y <= max_y; y += step)
	{
		float sy; EditorUI_WorldToScreen (0, y, NULL, &sy);
		EditorUI_FillClipped (cbx, view_left, floorf (sy), view_right - view_left, y == 0 ? 2 : 1, y == 0 ? 112 : 15, y == 0 ? 0.75f : EditorUI_GridLineAlpha (y, step));
	}
	EditorUI_DrawModels (cbx);
	int selected = EditorUI_Selected ();
	int count = ui.api.brush_count && ui.api.brush_bounds ? ui.api.brush_count (ui.api.context) : 0;
	for (int i = 0; i < count; ++i)
	{
		if (EditorUI_SectorMode ())
		{
			EditorUI_DrawSectorTop (cbx, i, ui.sector_mode == EDIT_SECTOR_VOLUME ? EditorUI_ShownSelected (EDITOR_ITEM_VOLUME, i) : i == selected);
			if (i == selected && ui.sector_mode == EDIT_SECTOR_VOLUME && ui_shown.count == 1)
			{
				vec3_t mins, maxs; float x, y;
				if (i == ui.drag_index && (ui.drag == EDIT_DRAG_MOVE || ui.drag == EDIT_DRAG_RESIZE))
				{ VectorCopy (ui.preview_mins, mins); VectorCopy (ui.preview_maxs, maxs); }
				else if (!ui.api.brush_bounds (ui.api.context, i, mins, maxs)) continue;
				EditorUI_WorldToScreen (maxs[h], mins[v], &x, &y);
				EditorUI_FillClipped (cbx, x - 4, y - 4, 8, 8, 111, 1);
			}
			continue;
		}
		vec3_t mins, maxs;
		if (!ui.api.brush_bounds (ui.api.context, i, mins, maxs)) continue;
		if (i == ui.drag_index && (ui.drag == EDIT_DRAG_MOVE || ui.drag == EDIT_DRAG_RESIZE))
		{
			VectorCopy (ui.preview_mins, mins); VectorCopy (ui.preview_maxs, maxs);
		}
		EditorUI_DrawBox (cbx, mins, maxs, EditorUI_ShownSelected (EDITOR_ITEM_VOLUME, i));
	}
	if (ui.drag == EDIT_DRAG_CREATE) EditorUI_DrawBox (cbx, ui.preview_mins, ui.preview_maxs, true);
	EditorUI_DrawMarquee (cbx);
	if (EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_VERTEX) EditorUI_DrawOrthoVertices (cbx, selected);
	if (ui.api.spawn_origin)
	{
		vec3_t origin;
		if (ui.api.spawn_origin (ui.api.context, origin))
		{
			float x, y; EditorUI_WorldToScreen (origin[h], origin[v], &x, &y);
			EditorUI_FillClipped (cbx, x - 6, y - 1, 13, 3, 111, 1);
			EditorUI_FillClipped (cbx, x - 1, y - 6, 3, 13, 111, 1);
		}
	}
	if (ui.api.point_count && ui.api.point_origin)
	{
		int points = ui.api.point_count (ui.api.context);
		for (int i = 0; i < points; ++i)
		{
			vec3_t origin; if (!ui.api.point_origin (ui.api.context, i, origin)) continue;
			vec3_t moved;
			if (ui.drag == EDIT_DRAG_POINT && ui.drag_index == i) VectorCopy (ui.point_preview, origin);
			else if (EditorUI_MovesWithDrag (EDITOR_ITEM_POINT, i) && EditorUI_MoveDelta (moved)) VectorAdd (origin, moved, origin);
			float x, y; EditorUI_WorldToScreen (origin[h], origin[v], &x, &y);
			int color = EditorUI_ShownSelected (EDITOR_ITEM_POINT, i) ? 15 : EditorUI_Hovered (EDITOR_ITEM_POINT, i) ? EDITOR_HOVER_COLOR : 111;
			editor_map_model_t model; qboolean is_model = ui.api.point_model && ui.api.point_model (ui.api.context, i, &model);
			vec3_t corners[8];
			if(is_model && EditorUI_ModelBounds(i,corners))
				for(unsigned corner=0;corner<8;++corner)for(unsigned axis=0;axis<3;++axis)if(!(corner&(1u<<axis)))
				{
					unsigned other=corner|(1u<<axis);float ax,ay,bx,by;
					EditorUI_WorldToScreen(corners[corner][h],corners[corner][v],&ax,&ay);
					EditorUI_WorldToScreen(corners[other][h],corners[other][v],&bx,&by);
					EditorUI_DrawTopLine(cbx,ax,ay,bx,by,color);
				}
			EditorUI_FillClipped (cbx, x - 5, y - 5, 11, 11, color, 1);
			EditorUI_FillClipped (cbx, x - 2, y - 2, 5, 5, is_model ? color : 0, 1);
			if(is_model && x>=view_left && x<view_right-16 && y>=EditorUI_Top()+10 && y<EditorUI_Bottom()-10)
				EditorUI_Text(cbx,x+8*EditorUI_Scale(),y-8*EditorUI_Scale(),model.model);
		}
	}
	EditorUI_DrawNodeMarkers (cbx);
	EditorUI_DrawGizmo (cbx);
	EditorUI_DrawNodes (cbx);
	EditorControls_Draw (cbx);
}

/* The perspective view clips convex source faces before projection.  Keeping
 * this independent of the compiled BSP lets edits appear immediately. */
#define EDITOR3D_NEAR 1.0f

typedef struct
{
	/* Screen coordinates and reversed, perspective-correct depth (near / z). */
	float xyz[EDITOR3D_MAX_CLIPPED][3];
	int count, color;
	qboolean selected, portal, source_outline, hover;
	/* With a material's picture to show: the face as it is in the world,
	 * where each corner is on the picture, and how brightly it is lit. */
	void *picture;
	float world[EDITOR3D_MAX_FACE][3], st[EDITOR3D_MAX_FACE][2], light;
	int world_count;
} editor3d_polygon_t;

static void Editor3D_Basis (vec3_t forward, vec3_t right, vec3_t up)
{
	float cy = cosf (ui.yaw), sy = sinf (ui.yaw), cp = cosf (ui.pitch), sp = sinf (ui.pitch);
	forward[0] = cp * cy; forward[1] = cp * sy; forward[2] = sp;
	/* Match Quake's camera basis: at yaw zero +X is forward and -Y is
	 * screen right. The opposite basis mirrors the entire 3D editor view. */
	right[0] = sy; right[1] = -cy; right[2] = 0;
	up[0] = -sp * cy; up[1] = -sp * sy; up[2] = cp;
}
static float Editor3D_Focal (void) { return q_max (1.0f, (EditorUI_Bottom () - EditorUI_Top ()) * 0.65f); }
static void Editor3D_Ray (float x, float y, vec3_t ray)
{
	vec3_t f, r, u;
	Editor3D_Basis (f, r, u);
	float sx = (x - EditorUI_CenterX ()) / Editor3D_Focal ();
	float sy = (EditorUI_CenterY () - y) / Editor3D_Focal ();
	for (int i = 0; i < 3; ++i) ray[i] = f[i] + sx * r[i] + sy * u[i];
}
static qboolean Editor3D_RayPlane (const vec3_t ray, const vec3_t point, const vec3_t normal, vec3_t result)
{
	float denominator = DotProduct (ray, normal);
	if (fabsf (denominator) < 0.00001f) return false;
	vec3_t delta;
	VectorSubtract (point, ui.camera, delta);
	float t = DotProduct (delta, normal) / denominator;
	if (t < EDITOR3D_NEAR || t > 1000000.0f) return false;
	VectorMA (ui.camera, t, ray, result);
	return true;
}
static qboolean Editor3D_FaceHit (const vec3_t *v, int count, const vec3_t ray, float *distance, vec3_t hit)
{
	if (count < 3) return false;
	vec3_t a, b, n;
	VectorSubtract (v[1], v[0], a); VectorSubtract (v[2], v[0], b); CrossProduct (a, b, n);
	float len = sqrtf (DotProduct (n, n));
	if (len < 0.0001f) return false;
	VectorScale (n, 1.0f / len, n);
	if (!Editor3D_RayPlane (ray, v[0], n, hit)) return false;
	float sign = 0;
	for (int i = 0; i < count; ++i)
	{
		vec3_t edge, to, cross;
		VectorSubtract (v[(i + 1) % count], v[i], edge); VectorSubtract (hit, v[i], to); CrossProduct (edge, to, cross);
		float side = DotProduct (cross, n);
		if (fabsf (side) < 0.01f) continue;
		if (sign && side * sign < 0) return false;
		sign = side;
	}
	vec3_t delta; VectorSubtract (hit, ui.camera, delta);
	*distance = DotProduct (delta, delta);
	return true;
}
typedef struct { float distance; int sector, face, source_face; vec3_t point; } editor3d_hit_t;

static void Editor3D_SaveFaceClick (editor_face_click_t *click, int x, int y, int sector, int face)
{
	click->valid = true;
	click->x = x; click->y = y; EditorUI_GetViewport (click->viewport);
	click->sector = sector; click->face = face;
	click->has_revision = ui.api.sector_revision != NULL;
	click->revision = click->has_revision ? ui.api.sector_revision (ui.api.context) : 0;
	VectorCopy (ui.camera, click->camera);
	click->yaw = ui.yaw; click->pitch = ui.pitch;
}
static qboolean EditorUI_SameViewport (const float rect[4])
{
	float now[4]; EditorUI_GetViewport (now);
	return !memcmp (now, rect, sizeof (now));
}
static qboolean Editor3D_SameFaceClickView (const editor_face_click_t *click)
{
	/* Do not reuse a ray after the camera, viewport, document, or mode changes. */
	return click->valid && ui.active && ui.perspective && EditorUI_SectorMode () && ui.sector_mode == EDIT_SECTOR_FACE &&
		EditorUI_SameViewport (click->viewport) && click->yaw == ui.yaw && click->pitch == ui.pitch &&
		!memcmp (click->camera, ui.camera, sizeof (vec3_t)) &&
		click->has_revision == (ui.api.sector_revision != NULL) &&
		(!click->has_revision || click->revision == ui.api.sector_revision (ui.api.context));
}
static qboolean Editor3D_ShouldCycleFace (int x, int y)
{
	const editor_face_click_t *click = &ui.last_face_click;
	float dx = (float)x - click->x, dy = (float)y - click->y;
	return Editor3D_SameFaceClickView (click) && dx * dx + dy * dy <= EDITOR3D_CLICK_RADIUS * EDITOR3D_CLICK_RADIUS &&
		click->sector == EditorUI_Selected () && click->face == ui.sector_face;
}
static int Editor3D_CompareHits (const void *a, const void *b)
{
	const editor3d_hit_t *x = a, *y = b;
	if (x->distance < y->distance) return -1;
	if (x->distance > y->distance) return 1;
	if (x->sector != y->sector) return x->sector < y->sector ? -1 : 1;
	return (x->source_face > y->source_face) - (x->source_face < y->source_face);
}
static int Editor3D_Pick (float x, float y, vec3_t point, int *display_face, int *source_face, editor3d_pick_t mode)
{
	if (!ui.api.brush_count || !ui.api.brush_face_count || !ui.api.brush_face_vertices) return -1;
	vec3_t ray; Editor3D_Ray (x, y, ray);
	editor3d_hit_t *hits = NULL; size_t nhits = 0, capacity = 0;
	qboolean sectors = EditorUI_SectorMode ();
	int count = ui.api.brush_count (ui.api.context);
	for (int i = 0; i < count; ++i)
	{
		int faces = ui.api.brush_face_count (ui.api.context, i);
		for (int face = 0; face < faces; ++face)
		{
			int source = sectors && ui.api.sector_face_id ? ui.api.sector_face_id (ui.api.context, i, face) : face;
			if (source < 0) continue;
			if (sectors && (ui.sector_mode == EDIT_SECTOR_VOLUME || mode == EDIT_PICK_OPAQUE) && ui.api.sector_face_is_portal &&
				ui.api.sector_face_is_portal (ui.api.context, i, source)) continue;
			vec3_t verts[EDITOR3D_MAX_FACE], hit;
			int n = ui.api.brush_face_vertices (ui.api.context, i, face, verts, EDITOR3D_MAX_FACE);
			float distance;
			if (n >= 3 && n <= EDITOR3D_MAX_FACE && Editor3D_FaceHit (verts, n, ray, &distance, hit))
			{
				size_t at = 0;
				while (at < nhits && (hits[at].sector != i || hits[at].source_face != source)) ++at;
				if (at < nhits && distance >= hits[at].distance) continue;
				if (at == nhits)
				{
					if (nhits == capacity)
					{
						size_t next = capacity ? capacity * 2 : 16;
						editor3d_hit_t *p = realloc (hits, next * sizeof (*p));
						if (!p) { free (hits); return -1; }
						hits = p; capacity = next;
					}
					++nhits;
				}
				hits[at].distance = distance; hits[at].sector = i; hits[at].face = face; hits[at].source_face = source;
				VectorCopy (hit, hits[at].point);
			}
		}
	}
	if (!nhits) { free (hits); return -1; }
	qsort (hits, nhits, sizeof (*hits), Editor3D_CompareHits);
	size_t selected = 0;
	if (mode == EDIT_PICK_NEXT || mode == EDIT_PICK_CURRENT)
		for (size_t i = 0; i < nhits; ++i)
			if (hits[i].sector == EditorUI_Selected () && hits[i].source_face == ui.sector_face)
			{ selected = mode == EDIT_PICK_NEXT ? (i + 1) % nhits : i; break; }
	int result = hits[selected].sector;
	VectorCopy (hits[selected].point, point);
	if (display_face) *display_face = hits[selected].face;
	if (source_face) *source_face = hits[selected].source_face;
	free (hits);
	return result;
}
static qboolean Editor3D_PointVisible (const vec3_t point)
{
	vec3_t forward, right, up, delta, hit; Editor3D_Basis (forward, right, up);
	VectorSubtract (point, ui.camera, delta); float depth = DotProduct (delta, forward);
	if (depth < EDITOR3D_NEAR) return false;
	float sx = EditorUI_CenterX () + DotProduct (delta, right) * Editor3D_Focal () / depth;
	float sy = EditorUI_CenterY () - DotProduct (delta, up) * Editor3D_Focal () / depth;
	if (Editor3D_Pick (sx, sy, hit, NULL, NULL, EDIT_PICK_OPAQUE) < 0) return true;
	VectorSubtract (hit, ui.camera, delta);
	return DotProduct (delta, forward) + 0.01f >= depth;
}
static int Editor3D_PickPoint (int x, int y, vec3_t position)
{
	if (!ui.api.point_count || !ui.api.point_origin) return -1;
	vec3_t forward, right, up; Editor3D_Basis (forward, right, up);
	float best = 12.0f * 12.0f, best_depth = FLT_MAX; int result = -1;
	int count = ui.api.point_count (ui.api.context);
	for (int i = 0; i < count; ++i)
	{
		vec3_t point, delta;
		if (!ui.api.point_origin (ui.api.context, i, point)) continue;
		VectorSubtract (point, ui.camera, delta); float depth = DotProduct (delta, forward);
		if (depth < EDITOR3D_NEAR) continue;
		float sx = EditorUI_CenterX () + DotProduct (delta, right) * Editor3D_Focal () / depth;
		float sy = EditorUI_CenterY () - DotProduct (delta, up) * Editor3D_Focal () / depth;
		float dx = sx - x, dy = sy - y, distance = dx * dx + dy * dy;
		if (distance > best || (distance == best && depth >= best_depth)) continue;
		if (!Editor3D_PointVisible (point)) continue;
		best = distance; best_depth = depth; result = i; VectorCopy (point, position);
	}
	return result;
}
/* ---- Node markers ----
 * The free nodes of the node document (editor_node_ui.h) are drawn as
 * diamonds at their Transform origins, in every view, and a click on one
 * selects it in the node inspector. Nodes without a Transform have no place
 * and no marker. The markers are read from the document on the main thread,
 * in EditorUI_Update, and the draw code reads only that snapshot.
 *
 * Which wins a click: an arrow of the gizmo first, as for everything; then a
 * marker over a brush or sector, always (they are small and drawn on top);
 * between a marker and a point entity, the nearer to the mouse in a 2D view,
 * or the nearer the camera in the 3D view, and the point entity if they tie.
 * In the 3D view a marker hidden behind solid geometry cannot be clicked.
 * Ctrl+click toggles the node without touching the map's selection; a plain
 * click selects the node only, unselecting the map, and may drag it to move
 * its origin. A click on anything else without Ctrl unselects the node. */
static void EditorUI_SnapshotNodes (void)
{
	ui_node_count = (int)EditorNodeMarkers_Build (EditorNodeUI_Document (), EditorNodeInspector_Selected (), ui_nodes, EDITOR_NODE_MARKERS_MAX);
}
/* Where a marker is drawn: moved while it is being dragged. */
static void EditorUI_NodeMarkerAt (const editor_node_marker_t *m, vec3_t origin, vec3_t pivot)
{
	VectorCopy (m->origin, origin); VectorCopy (m->pivot, pivot);
	if (ui.drag != EDIT_DRAG_NODE || ui.drag_index != (int)m->id) return;
	vec3_t moved; VectorSubtract (ui.point_preview, ui.point_original, moved);
	VectorAdd (origin, moved, origin); VectorAdd (pivot, moved, pivot);
}
static int EditorUI_NodeColor (const editor_node_marker_t *m)
{
	return m->selected ? EDITOR_NODE_SELECTED_COLOR : m->grabbable ? EDITOR_NODE_GRAB_COLOR : EDITOR_NODE_COLOR;
}
static int EditorUI_PickNode2D (float x, float y, const float *point)
{
	if (ui_node_count <= 0) return -1;
	const int h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	float wx, wy, d2; EditorUI_ScreenToWorld (x, y, &wx, &wy);
	const int index = EditorNodeMarkers_Pick2D (ui_nodes, (size_t)ui_node_count, h, v, wx, wy, 10.0f / ui.zoom, &d2);
	if (index < 0) return -1;
	if (point)
	{
		const float dx = point[h] - wx, dy = point[v] - wy;
		if (dx * dx + dy * dy <= d2) return -1; /* the point entity is as near */
	}
	return index;
}
static int Editor3D_PickNode (int x, int y, const float *point)
{
	if (ui_node_count <= 0) return -1;
	static editor_node_marker_t candidates[EDITOR_NODE_MARKERS_MAX];
	int count = ui_node_count;
	memcpy (candidates, ui_nodes, (size_t)count * sizeof (candidates[0]));
	vec3_t ray, forward, right, up; Editor3D_Ray ((float)x, (float)y, ray); Editor3D_Basis (forward, right, up);
	/* each marker is a box of 10 pixels' half size at its distance, at least 2 units */
	const float per_unit = 10.0f / Editor3D_Focal ();
	while (count > 0)
	{
		const int found = EditorNodeMarkers_Pick3D (candidates, (size_t)count, ui.camera, ray, 2.0f, per_unit, NULL);
		if (found < 0) return -1;
		vec3_t delta; VectorSubtract (candidates[found].origin, ui.camera, delta);
		const float depth = DotProduct (delta, forward);
		if (depth >= EDITOR3D_NEAR && Editor3D_PointVisible (candidates[found].origin))
		{
			if (point)
			{
				vec3_t to_point; VectorSubtract (point, ui.camera, to_point);
				if (DotProduct (to_point, forward) <= depth) return -1; /* the point entity is as near */
			}
			for (int i = 0; i < ui_node_count; ++i)
				if (ui_nodes[i].id == candidates[found].id) return i;
			return -1;
		}
		candidates[found] = candidates[--count]; /* hidden: try the others */
	}
	return -1;
}
static void EditorUI_PressNode (int index)
{
	const editor_node_marker_t *m = &ui_nodes[index];
	EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
	EditorUI_ResetFaceCycle ();
	ui.knife_pending = ui.knife_preview_valid = false;
	ui.drag_group = false;
	if (ui.ctrl)
	{
		EditorNodeInspector_Select (EditorNodeInspector_Selected () == m->id ? EDITOR_NODE_NONE : m->id);
		EditorUI_SnapshotNodes ();
		return;
	}
	EditorNodeInspector_Select (m->id);
	EditorUI_SelectOnly ((editor_item_t){EDITOR_ITEM_VOLUME, -1});
	EditorUI_SnapshotNodes ();
	ui.drag_index = (int)m->id; ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y;
	VectorCopy (m->origin, ui.point_original); VectorCopy (m->origin, ui.point_preview);
	if (ui.perspective)
	{
		vec3_t ray, right, up; Editor3D_Basis (ui.drag_normal, right, up); Editor3D_Ray (ui.mouse_x, ui.mouse_y, ray);
		if (!Editor3D_RayPlane (ray, m->origin, ui.drag_normal, ui.drag_point)) return; /* selected, not dragged */
	}
	else EditorUI_ScreenToWorld (ui.mouse_x, ui.mouse_y, &ui.anchor_x, &ui.anchor_y);
	ui.drag = EDIT_DRAG_NODE;
}
static void EditorUI_FinishNodeDrag (void)
{
	if (!memcmp (ui.point_original, ui.point_preview, sizeof (vec3_t))) return;
	if (EditorNodeUI_MoveOrigin ((editor_node_id_t)ui.drag_index, ui.point_preview)) EditorUI_SetStatus ("Node moved");
	EditorUI_SnapshotNodes ();
}
static void EditorUI_DrawNodeMarkers (cb_context_t *cbx)
{
	const int	h = EditorUI_HAxis (), v = EditorUI_VAxis ();
	const float scale = EditorUI_Scale ();
	for (int i = 0; i < ui_node_count; ++i)
	{
		const editor_node_marker_t *m = &ui_nodes[i];
		vec3_t origin, pivot; EditorUI_NodeMarkerAt (m, origin, pivot);
		const int color = EditorUI_NodeColor (m);
		float x, y; EditorUI_WorldToScreen (origin[h], origin[v], &x, &y);
		if (m->axis[0] || m->axis[1] || m->axis[2])
		{
			/* the joint's axis through the pivot, as it falls on this plane: a hinge's
			 * runs one way from a square at the pivot; a slider's runs both ways,
			 * with a tick across each end */
			float px, py; EditorUI_WorldToScreen (pivot[h], pivot[v], &px, &py);
			const float dx = m->axis[h], dy = -m->axis[v], length = sqrtf (dx * dx + dy * dy);
			if (m->slides)
			{
				if (length > 0.05f)
				{
					const float ax = px - dx * 24 * scale, ay = py - dy * 24 * scale, bx = px + dx * 24 * scale, by = py + dy * 24 * scale;
					const float nx = -dy / length * 4 * scale, ny = dx / length * 4 * scale;
					EditorUI_DrawTopLine (cbx, ax, ay, bx, by, color);
					EditorUI_DrawTopLine (cbx, ax - nx, ay - ny, ax + nx, ay + ny, color);
					EditorUI_DrawTopLine (cbx, bx - nx, by - ny, bx + nx, by + ny, color);
				}
			}
			else
			{
				EditorUI_FillClipped (cbx, px - 2 * scale, py - 2 * scale, 4 * scale + 1, 4 * scale + 1, color, 1);
				if (length > 0.05f) EditorUI_DrawTopLine (cbx, px, py, px + dx * 24 * scale, py + dy * 24 * scale, color);
			}
		}
		if (m->has_box)
		{
			/* the Model's bounds, moved with a drag as the marker is */
			float x0, y0, x1, y1;
			EditorUI_WorldToScreen (m->mins[h] + origin[h] - m->origin[h], m->mins[v] + origin[v] - m->origin[v], &x0, &y0);
			EditorUI_WorldToScreen (m->maxs[h] + origin[h] - m->origin[h], m->maxs[v] + origin[v] - m->origin[v], &x1, &y1);
			EditorUI_DrawTopLine (cbx, x0, y0, x1, y0, color); EditorUI_DrawTopLine (cbx, x1, y0, x1, y1, color);
			EditorUI_DrawTopLine (cbx, x1, y1, x0, y1, color); EditorUI_DrawTopLine (cbx, x0, y1, x0, y0, color);
		}
		const float r = (m->selected ? 8.0f : 6.0f) * scale;
		if (x < EditorUI_Left () - r || x > EditorUI_Right () + r || y < EditorUI_Top () - r || y > EditorUI_Bottom () + r) continue;
		EditorUI_DrawTopLine (cbx, x - r, y, x, y - r, color); EditorUI_DrawTopLine (cbx, x, y - r, x + r, y, color);
		EditorUI_DrawTopLine (cbx, x + r, y, x, y + r, color); EditorUI_DrawTopLine (cbx, x, y + r, x - r, y, color);
		if (m->grabbable) EditorUI_FillClipped (cbx, x - 2 * scale, y - 2 * scale, 4 * scale + 1, 4 * scale + 1, color, 1);
	}
}
static void Editor3D_DrawNodeMarkers (cb_context_t *cbx)
{
	const float scale = EditorUI_Scale ();
	for (int i = 0; i < ui_node_count; ++i)
	{
		const editor_node_marker_t *m = &ui_nodes[i];
		vec3_t origin, pivot; EditorUI_NodeMarkerAt (m, origin, pivot);
		const int color = EditorUI_NodeColor (m);
		if (m->axis[0] || m->axis[1] || m->axis[2])
		{
			float edge[2][3];
			if (m->slides)
			{
				/* a slider: both ways along the axis, with a tick across each end (square to the axis, on a world axis) */
				vec3_t a, b, tick;
				VectorMA (pivot, -24.0f, m->axis, a); VectorMA (pivot, 24.0f, m->axis, b);
				if (Editor3D_ProjectEdge (a, b, edge)) Editor3D_Line (cbx, edge[0], edge[1], color);
				const vec3_t other = {fabsf (m->axis[2]) < 0.9f ? 0.0f : 1.0f, 0.0f, fabsf (m->axis[2]) < 0.9f ? 1.0f : 0.0f};
				CrossProduct (m->axis, other, tick);
				const float tick_length = sqrtf (DotProduct (tick, tick));
				if (tick_length > 1e-6f) VectorScale (tick, 1.0f / tick_length, tick);
				for (int end_at = 0; end_at < 2; ++end_at)
				{
					vec3_t lo, hi, centre;
					VectorCopy (end_at ? b : a, centre);
					VectorMA (centre, -4.0f, tick, lo); VectorMA (centre, 4.0f, tick, hi); 
					if (Editor3D_ProjectEdge (lo, hi, edge)) Editor3D_Line (cbx, edge[0], edge[1], color);
				}
			}
			else
			{
				vec3_t end; VectorMA (pivot, 24.0f, m->axis, end);
				if (Editor3D_ProjectEdge (pivot, end, edge)) Editor3D_Line (cbx, edge[0], edge[1], color);
			}
		}
		if (m->has_box)
		{
			/* the Model's bounds: twelve edges */
			vec3_t lo, hi;
			for (int k = 0; k < 3; ++k) { lo[k] = m->mins[k] + origin[k] - m->origin[k]; hi[k] = m->maxs[k] + origin[k] - m->origin[k]; }
			for (int e = 0; e < 12; ++e)
			{
				const int axis = e / 4, a = (axis + 1) % 3, b = (axis + 2) % 3;
				vec3_t p, q; float edge[2][3];
				p[axis] = lo[axis]; q[axis] = hi[axis];
				p[a] = q[a] = (e & 1) ? hi[a] : lo[a];
				p[b] = q[b] = (e & 2) ? hi[b] : lo[b];
				if (Editor3D_ProjectEdge (p, q, edge)) Editor3D_Line (cbx, edge[0], edge[1], color);
			}
		}
		float c[3]; if (!Editor3D_ProjectPoint (origin, c)) continue;
		const float r = (m->selected ? 8.0f : 6.0f) * scale;
		const float left[3] = {c[0] - r, c[1], c[2]}, top[3] = {c[0], c[1] - r, c[2]}, right[3] = {c[0] + r, c[1], c[2]}, bottom[3] = {c[0], c[1] + r, c[2]};
		Editor3D_Line (cbx, left, top, color); Editor3D_Line (cbx, top, right, color);
		Editor3D_Line (cbx, right, bottom, color); Editor3D_Line (cbx, bottom, left, color);
		if (m->grabbable)
		{
			const float a[3] = {c[0] - 2 * scale, c[1], c[2]}, b[3] = {c[0] + 2 * scale, c[1], c[2]};
			const float d[3] = {c[0], c[1] - 2 * scale, c[2]}, e[3] = {c[0], c[1] + 2 * scale, c[2]};
			Editor3D_Line (cbx, a, b, color); Editor3D_Line (cbx, d, e, color);
		}
	}
}
static qboolean Editor3D_PlaceLight (void)
{
	vec3_t ray, point, hit; Editor3D_Ray (ui.mouse_x, ui.mouse_y, ray);
	float length = sqrtf (DotProduct (ray, ray));
	if (length < 0.0001f) return false;
	VectorScale (ray, 1.0f / length, ray);
	int polygon = -1;
	int sector = Editor3D_Pick (ui.mouse_x, ui.mouse_y, hit, &polygon, NULL, EDIT_PICK_OPAQUE);
	vec3_t normal;
	if (sector >= 0 && ui.api.brush_face_vertices)
	{
		vec3_t vertices[EDITOR3D_MAX_FACE], a, b, toward;
		int n = ui.api.brush_face_vertices (ui.api.context, sector, polygon, vertices, EDITOR3D_MAX_FACE);
		if (n < 3) return false;
		VectorSubtract (vertices[1], vertices[0], a); VectorSubtract (vertices[2], vertices[0], b);
		CrossProduct (a, b, normal); length = sqrtf (DotProduct (normal, normal));
		if (length < 0.0001f) return false;
		VectorScale (normal, 1.0f / length, normal); VectorSubtract (ui.camera, hit, toward);
		if (DotProduct (normal, toward) < 0) VectorScale (normal, -1.0f, normal);
		/* Snap can shift a point by up to half a grid step along each axis.
		 * Offset along the surface normal first, then reject candidates hidden
		 * by this or a neighboring wall. */
		for (int attempt = 0; attempt < 8; ++attempt)
		{
			VectorMA (hit, 24.0f + attempt * ui.grid, normal, point);
			for (int i = 0; i < 3; ++i) point[i] = EditorUI_Snap (point[i]);
			if (Editor3D_PointVisible (point)) return ui.api.point_create_light (ui.api.context, point);
		}
	}
	else
	{
		VectorMA (ui.camera, 96.0f, ray, point);
		for (int i = 0; i < 3; ++i) point[i] = EditorUI_Snap (point[i]);
		if (Editor3D_PointVisible (point)) return ui.api.point_create_light (ui.api.context, point);
	}
	EditorUI_SetStatus ("Could not place a light in front of the visible surface"); return false;
}
/* Snap a face hit to its actual source polygon boundary, not a display
 * triangulation edge. Grid snapping is parameterized along that edge, so it
 * stays on sloped and off-grid geometry as well. */
static qboolean Editor3D_KnifeBoundary (int sector, int face, const vec3_t hit, vec3_t out)
{
	if (!ui.api.sector_source_face_vertices) return false;
	int n = ui.api.sector_source_face_vertices (ui.api.context, sector, face, NULL, 0);
	if (n < 3 || n > 65536) return false;
	vec3_t *v = malloc ((size_t)n * sizeof (*v));
	if (!v) return false;
	if (ui.api.sector_source_face_vertices (ui.api.context, sector, face, v, n) != n) { free (v); return false; }
	float best = FLT_MAX, best_t = 0; int edge = -1;
	for (int i = 0; i < n; ++i)
	{
		vec3_t d, h, delta;
		VectorSubtract (v[(i + 1) % n], v[i], d); VectorSubtract (hit, v[i], h);
		float len = DotProduct (d, d);
		if (len < 0.000001f) continue;
		float t = CLAMP (0.0f, DotProduct (h, d) / len, 1.0f);
		VectorMA (v[i], t, d, delta); VectorSubtract (hit, delta, delta);
		float dist = DotProduct (delta, delta);
		if (dist < best) { best = dist; best_t = t; edge = i; }
	}
	if (edge < 0) { free (v); return false; }
	vec3_t d; VectorSubtract (v[(edge + 1) % n], v[edge], d);
	int axis = 0; for (int i = 1; i < 3; ++i) if (fabsf (d[i]) > fabsf (d[axis])) axis = i;
	float value = v[edge][axis] + best_t * d[axis];
	float snapped = CLAMP (0.0f, (EditorUI_Snap (value) - v[edge][axis]) / d[axis], 1.0f);
	/* An endpoint is also a snap candidate, even on an off-grid edge. */
	if (best_t < fabsf (snapped - best_t)) snapped = 0;
	if (1.0f - best_t < fabsf (snapped - best_t)) snapped = 1;
	VectorMA (v[edge], snapped, d, out);
	free (v); return true;
}
static qboolean Editor3D_KnifePoint (float x, float y, int *sector, int *face, vec3_t point)
{
	vec3_t hit; int polygon = -1, source = -1;
	int found = Editor3D_Pick (x, y, hit, &polygon, &source, EDIT_PICK_CURRENT);
	if (found < 0 || source < 0 || !Editor3D_KnifeBoundary (found, source, hit, point)) return false;
	*sector = found; *face = source; return true;
}
static qboolean Editor3D_Ground (float x, float y, vec3_t point)
{
	vec3_t ray, ground = {0, 0, 0}, up = {0, 0, 1};
	Editor3D_Ray (x, y, ray);
	return Editor3D_RayPlane (ray, ground, up, point);
}
/* Prefer a nearby existing vertex over the grid, including off-grid vertices
 * in other sectors. Limit both screen and world distance so a vertex hidden
 * much farther along the viewing ray cannot unexpectedly win. */
static qboolean Editor3D_SnapVertex (const vec3_t raw, vec3_t snapped)
{
	ui.vertex_snap = false;
	if (!ui.api.brush_count || !ui.api.sector_vertex_count || !ui.api.sector_vertex) return false;
	vec3_t forward, right, up, delta;
	Editor3D_Basis (forward, right, up);
	VectorSubtract (raw, ui.camera, delta);
	float depth = DotProduct (delta, forward);
	if (depth < EDITOR3D_NEAR) return false;
	float raw_x = EditorUI_CenterX () + DotProduct (delta, right) * Editor3D_Focal () / depth;
	float raw_y = EditorUI_CenterY () - DotProduct (delta, up) * Editor3D_Focal () / depth;
	float best = EDITOR3D_VERTEX_SNAP_DISTANCE * EDITOR3D_VERTEX_SNAP_DISTANCE;
	int sectors = ui.api.brush_count (ui.api.context);
	for (int sector = 0; sector < sectors; ++sector)
	{
		vec3_t mins, maxs;
		if (ui.api.brush_bounds && ui.api.brush_bounds (ui.api.context, sector, mins, maxs))
		{
			qboolean near = true;
			for (int i = 0; i < 3; ++i)
				if (raw[i] < mins[i] - EDITOR3D_VERTEX_SNAP_DISTANCE || raw[i] > maxs[i] + EDITOR3D_VERTEX_SNAP_DISTANCE) near = false;
			if (!near) continue;
		}
		int count = ui.api.sector_vertex_count (ui.api.context, sector);
		for (int vertex = 0; vertex < count; ++vertex)
		{
			vec3_t point, offset, source_offset;
			if ((sector == ui.drag_index && vertex == ui.sector_vertex) ||
				!ui.api.sector_vertex (ui.api.context, sector, vertex, point)) continue;
			if (!isfinite (point[0]) || !isfinite (point[1]) || !isfinite (point[2])) continue;
			/* Coincident vertices already move with the source; they are not
			 * a separate snap target when the pointer returns to the origin. */
			if (ui.api.sector_vertex_coincident &&
				ui.api.sector_vertex_coincident (ui.api.context, ui.drag_index, ui.sector_vertex, sector, vertex)) continue;
			VectorSubtract (point, ui.vertex_origin, source_offset);
			/* Distinct document vertices can collapse to the same viewport
			 * float. Do not silently snap to an indistinguishable target. */
			if (ui.api.sector_vertex_coincident && DotProduct (source_offset, source_offset) == 0) continue;
			if (!ui.api.sector_vertex_coincident && DotProduct (source_offset, source_offset) < 0.000001f &&
				(!ui.api.sector_same_vertex || ui.api.sector_same_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, sector, vertex))) continue;
			VectorSubtract (point, raw, offset);
			float distance = DotProduct (offset, offset);
			if (distance >= best) continue;
			VectorSubtract (point, ui.camera, delta);
			float z = DotProduct (delta, forward);
			if (z < EDITOR3D_NEAR) continue;
			float x = EditorUI_CenterX () + DotProduct (delta, right) * Editor3D_Focal () / z;
			float y = EditorUI_CenterY () - DotProduct (delta, up) * Editor3D_Focal () / z;
			float dx = x - raw_x, dy = y - raw_y;
			if (dx * dx + dy * dy > EDITOR3D_VERTEX_SNAP_PIXELS * EDITOR3D_VERTEX_SNAP_PIXELS) continue;
			best = distance;
			VectorCopy (point, snapped);
			ui.vertex_snap_sector = sector; ui.vertex_snap_vertex = vertex;
			ui.vertex_snap = true;
		}
	}
	return ui.vertex_snap;
}
static void Editor3D_UpdateDrag (void)
{
	if (ui.drag == EDIT_DRAG_FACE)
	{
		ui.face_distance = EditorUI_Snap ((ui.start_y - ui.mouse_y) * 0.5f);
		return;
	}
	vec3_t ray, hit;
	Editor3D_Ray (ui.mouse_x, ui.mouse_y, ray);
	if (ui.drag == EDIT_DRAG_EDGE && Editor3D_RayPlane (ray, ui.edge_origin, ui.drag_normal, hit))
	{
		float dx = ui.mouse_x - ui.start_x, dy = ui.mouse_y - ui.start_y;
		for (int k = 0; k < 3; ++k)
		{
			float delta = hit[k] - ui.drag_point[k];
			ui.edge_delta[k] = dx * dx + dy * dy > EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD && fabsf (delta) > 0.0001f ?
				EditorUI_Snap (delta) : 0.0f;
		}
	}
	else if ((ui.drag == EDIT_DRAG_POINT || ui.drag == EDIT_DRAG_NODE) && Editor3D_RayPlane (ray, ui.point_original, ui.drag_normal, hit))
	{
		VectorCopy (ui.point_original, ui.point_preview);
		float dx = ui.mouse_x - ui.start_x, dy = ui.mouse_y - ui.start_y;
		if (dx * dx + dy * dy <= EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD) return;
		for (int i = 0; i < 3; ++i)
		{
			float delta = hit[i] - ui.drag_point[i];
			if (fabsf (delta) > 0.0001f) ui.point_preview[i] = EditorUI_Snap (ui.point_original[i] + delta);
		}
	}
	else if (ui.drag == EDIT_DRAG_CREATE)
	{
		if (!Editor3D_Ground (ui.mouse_x, ui.mouse_y, hit)) return;
		hit[0] = EditorUI_Snap (hit[0]); hit[1] = EditorUI_Snap (hit[1]);
		ui.preview_mins[0] = q_min (ui.anchor_x, hit[0]); ui.preview_maxs[0] = q_max (ui.anchor_x, hit[0]);
		ui.preview_mins[1] = q_min (ui.anchor_y, hit[1]); ui.preview_maxs[1] = q_max (ui.anchor_y, hit[1]);
	}
	else if (ui.drag == EDIT_DRAG_MOVE && Editor3D_RayPlane (ray, ui.drag_point, ui.drag_normal, hit))
	{
		float dx = ui.mouse_x - ui.start_x, dy = ui.mouse_y - ui.start_y;
		for (int i = 0; i < 3; ++i)
		{
			float delta = hit[i] - ui.drag_point[i];
			if (dx * dx + dy * dy <= EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD || fabsf (delta) < 0.0001f) delta = 0;
			else delta = EditorUI_Snap (ui.original_mins[i] + delta) - ui.original_mins[i];
			ui.preview_mins[i] = ui.original_mins[i] + delta;
			ui.preview_maxs[i] = ui.original_maxs[i] + delta;
		}
	}
	else if (ui.drag == EDIT_DRAG_VERTEX && Editor3D_RayPlane (ray, ui.vertex_origin, ui.drag_normal, hit))
	{
		float dx = ui.mouse_x - ui.start_x, dy = ui.mouse_y - ui.start_y;
		if (dx * dx + dy * dy > EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD) ui.vertex_dragged = true;
		if (!ui.vertex_dragged)
		{
			VectorCopy (ui.vertex_origin, ui.vertex_preview);
			ui.vertex_snap = false;
			return;
		}
		vec3_t raw;
		for (int i = 0; i < 3; ++i)
			raw[i] = ui.vertex_origin[i] + hit[i] - ui.drag_point[i];
		if (!Editor3D_SnapVertex (raw, ui.vertex_preview))
			for (int i = 0; i < 3; ++i)
				ui.vertex_preview[i] = fabsf (hit[i] - ui.drag_point[i]) > 0.0001f ? EditorUI_Snap (raw[i]) : ui.vertex_origin[i];
	}
}
static void Editor3D_Update (int x, int y)
{
	if (ui.face_press.valid)
	{
		float dx = (float)x - ui.face_press.x, dy = (float)y - ui.face_press.y;
		if (dx * dx + dy * dy > EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD)
			ui.face_press_dragged = true;
	}
	if (ui.drag == EDIT_DRAG_PAN)
	{
		if (x != ui.mouse_x || y != ui.mouse_y) EditorUI_ResetFaceCycle ();
		ui.yaw -= (x - ui.mouse_x) * 0.005f;
		ui.pitch = CLAMP (-1.53f, ui.pitch - (y - ui.mouse_y) * 0.005f, 1.53f);
	}
	double dt = ui.last_update > 0 ? realtime - ui.last_update : 0;
	ui.last_update = realtime;
	dt = CLAMP (0.0, dt, 0.1);
	float speed = (ui.shift ? 640.0f : 320.0f) * (float)dt;
	float forward = (float)ui.move_forward - (float)ui.move_back;
	float right = (float)ui.move_right - (float)ui.move_left;
	if (speed != 0 && (forward || right || ui.move_up != ui.move_down)) EditorUI_ResetFaceCycle ();
	/* Forward and back fly along the view direction, pitch included; strafing
	 * stays level and Q/E move along world Z, so they remain usable when
	 * looking straight up or down. */
	vec3_t view_forward, view_right, view_up; Editor3D_Basis (view_forward, view_right, view_up);
	VectorMA (ui.camera, speed * forward, view_forward, ui.camera);
	VectorMA (ui.camera, speed * right, view_right, ui.camera);
	ui.camera[2] += speed * ((float)ui.move_up - (float)ui.move_down);
	ui.mouse_x = x; ui.mouse_y = y;
	if (ui.sector_mode == EDIT_SECTOR_KNIFE)
	{
		int sector = -1, face = -1;
		ui.knife_preview_valid = EditorUI_InViewport (x, y) && Editor3D_KnifePoint (x, y, &sector, &face, ui.knife_preview) &&
			(!ui.knife_pending || sector == ui.knife_sector);
	}
	if (ui.drag == EDIT_DRAG_GIZMO) EditorUI_UpdateGizmo ();
	if (ui.drag == EDIT_DRAG_CREATE || ui.drag == EDIT_DRAG_MOVE || ui.drag == EDIT_DRAG_FACE || ui.drag == EDIT_DRAG_VERTEX || ui.drag == EDIT_DRAG_POINT ||
		ui.drag == EDIT_DRAG_NODE)
		Editor3D_UpdateDrag ();
}
static int Editor3D_NearestVertex (int sector, float mouse_x, float mouse_y, vec3_t position)
{
	if (!ui.api.sector_vertex_count || !ui.api.sector_vertex) return -1;
	vec3_t forward, right, up;
	Editor3D_Basis (forward, right, up);
	int best = -1; float best_dist = 14.0f * 14.0f;
	int count = ui.api.sector_vertex_count (ui.api.context, sector);
	for (int i = 0; i < count; ++i)
	{
		vec3_t vertex, delta;
		if (!ui.api.sector_vertex (ui.api.context, sector, i, vertex)) continue;
		VectorSubtract (vertex, ui.camera, delta);
		float depth = DotProduct (delta, forward);
		if (depth < EDITOR3D_NEAR) continue;
		float sx = EditorUI_CenterX () + DotProduct (delta, right) * Editor3D_Focal () / depth;
		float sy = EditorUI_CenterY () - DotProduct (delta, up) * Editor3D_Focal () / depth;
		float dx = sx - mouse_x, dy = sy - mouse_y, d = dx * dx + dy * dy;
		if (d < best_dist) { best = i; best_dist = d; VectorCopy (vertex, position); }
	}
	return best;
}
static qboolean Editor3D_KeyEvent (int key, qboolean down)
{
	qboolean sectors = EditorUI_SectorMode ();
	/* Always process movement releases, even when Ctrl was pressed afterwards. */
	if (!ui.ctrl || !down)
	{
		if (key == 'w') { ui.move_forward = down; return true; }
		if (key == 's') { ui.move_back = down; return true; }
		if (key == 'a') { ui.move_left = down; return true; }
		if (key == 'd') { ui.move_right = down; return true; }
		if (key == 'e') { ui.move_up = down; return true; }
		if (key == 'q') { ui.move_down = down; return true; }
	}
	if (key == K_MOUSE2 || key == K_MOUSE3)
	{
		if (down && ui.drag == EDIT_DRAG_NONE && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
		{ ui.drag = EDIT_DRAG_PAN; ui.context_x = ui.mouse_x; ui.context_y = ui.mouse_y; }
		else if (!down && ui.drag == EDIT_DRAG_PAN)
		{
			ui.drag = EDIT_DRAG_NONE;
			if (key == K_MOUSE2) EditorUI_ContextClick ();
		}
		return true;
	}
	if ((key == K_MWHEELUP || key == K_MWHEELDOWN) && down && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
	{
		EditorUI_ResetFaceCycle ();
		vec3_t f, r, u; Editor3D_Basis (f, r, u);
		VectorMA (ui.camera, key == K_MWHEELUP ? 32 : -32, f, ui.camera);
		return true;
	}
	if (key == K_MOUSE1)
	{
		if (down && ui.drag == EDIT_DRAG_NONE && !EditorUI_Creating () && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
		{
			const int arrow = ui.ctrl ? -1 : EditorUI_GizmoAxisAt (ui.mouse_x, ui.mouse_y);
			if (arrow >= 0) { EditorUI_BeginGizmo (arrow); return true; }
			vec3_t position; int point = Editor3D_PickPoint (ui.mouse_x, ui.mouse_y, position);
			const int node = Editor3D_PickNode (ui.mouse_x, ui.mouse_y, point >= 0 && ui.api.point_select ? position : NULL);
			if (node >= 0) { EditorUI_PressNode (node); return true; }
			if (!ui.ctrl) EditorNodeInspector_Select (EDITOR_NODE_NONE);
			if (point >= 0 && ui.api.point_select)
			{
				const qboolean toggled = EditorUI_PressItem ((editor_item_t){EDITOR_ITEM_POINT, point});
				EditorUI_ClearPendingPortal (); EditorUI_ResetFaceCycle ();
				ui.knife_pending = ui.knife_preview_valid = false; EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
				if (toggled) return true;
				vec3_t ray, right, up; Editor3D_Basis (ui.drag_normal, right, up); Editor3D_Ray (ui.mouse_x, ui.mouse_y, ray);
				if (Editor3D_RayPlane (ray, position, ui.drag_normal, ui.drag_point))
				{
					ui.drag_index = point; ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y;
					VectorCopy (position, ui.point_original); VectorCopy (position, ui.point_preview);
					ui.point_revision = ui.api.sector_revision ? ui.api.sector_revision (ui.api.context) : 0;
					ui.drag = EDIT_DRAG_POINT;
				}
				return true;
			}
		}
		if (sectors && ui.sector_mode == EDIT_SECTOR_KNIFE)
		{
			if (down && ui.drag == EDIT_DRAG_NONE && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
			{
				int sector = -1, face = -1; vec3_t point;
				if (!Editor3D_KnifePoint (ui.mouse_x, ui.mouse_y, &sector, &face, point))
					EditorUI_SetStatus ("Knife: click one face edge, then another on the same surface");
				else if (!ui.knife_pending)
				{
					if (ui.api.select) ui.api.select (ui.api.context, sector);
					ui.sector_face = ui.knife_face = face; ui.knife_sector = sector;
					ui.knife_revision = ui.api.sector_revision ? ui.api.sector_revision (ui.api.context) : 0;
					VectorCopy (point, ui.knife_start); ui.knife_pending = true; ui.knife_preview_valid = false;
					EditorUI_SetStatus ("Knife: select the second edge on the same surface");
				}
				else if (sector != ui.knife_sector)
					EditorUI_SetStatus ("Knife: choose the second edge on the same surface");
				else
				{
					char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
					if (ui.api.sector_knife && ui.api.sector_knife (ui.api.context, sector, face, ui.knife_start, point))
					{
						ui.knife_pending = ui.knife_preview_valid = false; ui.sector_face = -1;
						EditorUI_ClearPendingPortal (); EditorUI_SetStatus ("Knife cut complete");
					}
					else EditorUI_FallbackError (old_status, "Knife cut rejected; choose two distinct edges");
				}
			}
			return true;
		}
		if (down && ui.drag == EDIT_DRAG_NONE && !EditorUI_InViewport (ui.mouse_x, ui.mouse_y)) EditorUI_ResetFaceCycle ();
		if (down && ui.drag == EDIT_DRAG_NONE && EditorUI_InViewport (ui.mouse_x, ui.mouse_y))
		{
			vec3_t point;
			if (EditorUI_Creating ())
			{
				EditorUI_ResetFaceCycle ();
				if (!Editor3D_Ground (ui.mouse_x, ui.mouse_y, point)) { EditorUI_SetStatus ("Aim toward the ground plane to create a brush"); return true; }
				ui.anchor_x = EditorUI_Snap (point[0]); ui.anchor_y = EditorUI_Snap (point[1]);
				ui.preview_mins[0] = ui.anchor_x; ui.preview_mins[1] = ui.anchor_y; ui.preview_mins[2] = 0;
				ui.preview_maxs[0] = ui.anchor_x; ui.preview_maxs[1] = ui.anchor_y; ui.preview_maxs[2] = sectors ? 128 : 64;
				ui.drag = EDIT_DRAG_CREATE;
			}
			else
			{
				if (sectors && ui.sector_mode == EDIT_SECTOR_EDGE)
				{
					int edge_sector = -1, edge_face = -1, edge = -1; vec3_t edge_origin;
					if (Editor3D_NearestEdge (ui.mouse_x, ui.mouse_y, &edge_sector, &edge_face, &edge, edge_origin))
					{
						if (ui.api.select) ui.api.select (ui.api.context, edge_sector);
						ui.drag_index = edge_sector; EditorUI_ClearVertexSelection ();
						if (ui.ctrl) EditorUI_ToggleEdge (edge_sector, edge_face, edge);
						else EditorUI_SelectEdgeOnly (edge_sector, edge_face, edge);
						if (!ui.ctrl && ui.sector_edge >= 0)
						{
							vec3_t ray, right, up;
							Editor3D_Basis (ui.drag_normal, right, up);
							Editor3D_Ray (ui.mouse_x, ui.mouse_y, ray);
							if (Editor3D_RayPlane (ray, edge_origin, ui.drag_normal, ui.drag_point))
							{
								VectorCopy (edge_origin, ui.edge_origin);
								ui.edge_delta[0] = ui.edge_delta[1] = ui.edge_delta[2] = 0;
								ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y;
								ui.drag = EDIT_DRAG_EDGE;
							}
						}
					}
					else if (!ui.ctrl) EditorUI_ClearEdgeSelection ();
					return true;
				}
				int polygon = -1, face = -1;
				qboolean face_mode = sectors && ui.sector_mode == EDIT_SECTOR_FACE;
				/* Repeated clicks in one spot cycle the faces under the
				 * pointer. Ctrl does that too when the click repeats on the
				 * same spot, and otherwise collects faces into a selection. */
				qboolean cycle = face_mode && Editor3D_ShouldCycleFace (ui.mouse_x, ui.mouse_y);
				qboolean repeat = cycle && !ui.ctrl;
				qboolean ctrl_cycle = cycle && ui.ctrl;
				int previous_sector = EditorUI_Selected (), previous_face = ui.sector_face;
				/* Preserve the current hit on press so a drag still moves the
				 * face the user saw. Advance a repeated click only on release. */
				editor3d_pick_t pick_mode = cycle ? (ctrl_cycle ? EDIT_PICK_NEXT : EDIT_PICK_CURRENT) : EDIT_PICK_NEAREST;
				int selected = Editor3D_Pick (ui.mouse_x, ui.mouse_y, point, &polygon, &face, pick_mode);
				if (face_mode && selected >= 0)
				{
					Editor3D_SaveFaceClick (&ui.face_press, ui.mouse_x, ui.mouse_y, selected, face);
					ui.face_press_dragged = false;
					ui.face_press_cycle = repeat && selected == previous_sector && face == previous_face;
				}
				else EditorUI_ResetFaceCycle ();
				if (sectors && ui.sector_mode == EDIT_SECTOR_VERTEX && selected < 0) selected = EditorUI_Selected ();
				/* Whole volumes can be collected into a selection; the face
				 * tool can collect faces. */
				const qboolean whole = !sectors || ui.sector_mode == EDIT_SECTOR_VOLUME;
				ui.drag_group = false;
				if (whole && selected >= 0) { if (EditorUI_PressItem ((editor_item_t){EDITOR_ITEM_VOLUME, selected})) return true; }
				else if (whole && ui.ctrl && EditorUI_MultiSelect ()) return true; /* Ctrl on nothing keeps the selection */
				else if (ui.api.select) ui.api.select (ui.api.context, selected);
				ui.drag_index = selected;
				if (selected >= 0 && sectors && ui.sector_mode == EDIT_SECTOR_FACE)
				{
					EditorUI_ClearVertexSelection ();
					if (face >= 0)
					{
						if (ui.ctrl && !ctrl_cycle) EditorUI_ToggleFace (selected, face);
						else EditorUI_SelectFaceOnly (selected, face);
					}
					/* A plain click on the face also arms its normal drag;
					 * Ctrl only changes which faces are selected. */
					if (!ui.ctrl && ui.sector_face >= 0 && ui.api.brush_face_vertices)
					{
						vec3_t verts[EDITOR3D_MAX_FACE], a, b;
						int n = ui.api.brush_face_vertices (ui.api.context, selected, polygon, verts, EDITOR3D_MAX_FACE);
						if (n >= 3)
						{
							VectorSubtract (verts[1], verts[0], a); VectorSubtract (verts[2], verts[0], b);
							CrossProduct (a, b, ui.face_normal);
							float length = sqrtf (DotProduct (ui.face_normal, ui.face_normal));
							if (length > 0.0001f)
							{
								VectorScale (ui.face_normal, 1.0f / length, ui.face_normal);
								ui.start_y = ui.mouse_y; ui.face_distance = 0; ui.drag = EDIT_DRAG_FACE;
							}
						}
					}
				}
				else if (selected >= 0 && sectors && ui.sector_mode == EDIT_SECTOR_VERTEX)
				{
					int vertex = Editor3D_NearestVertex (selected, ui.mouse_x, ui.mouse_y, ui.vertex_origin);
					ui.sector_face = -1;
					if (vertex >= 0)
					{
						if (ui.ctrl) { EditorUI_ToggleVertex (selected, vertex); return true; }
						EditorUI_SelectVertexOnly (selected, vertex);
						ui.drag_index = selected; ui.sector_vertex = vertex;
						vec3_t ray, right, up;
						Editor3D_Basis (ui.drag_normal, right, up); Editor3D_Ray (ui.mouse_x, ui.mouse_y, ray);
						if (Editor3D_RayPlane (ray, ui.vertex_origin, ui.drag_normal, ui.drag_point))
						{
							VectorCopy (ui.vertex_origin, ui.vertex_preview); ui.drag = EDIT_DRAG_VERTEX;
							ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y; ui.vertex_snap = ui.vertex_dragged = false;
						}
					}
					else if (!ui.ctrl) { EditorUI_ClearVertexSelection (); EditorUI_SetStatus ("Click near a visible vertex"); }
				}
				else if (selected >= 0 && ui.api.brush_bounds && ui.api.brush_bounds (ui.api.context, selected, ui.original_mins, ui.original_maxs))
				{
					vec3_t right, up; Editor3D_Basis (ui.drag_normal, right, up); VectorCopy (point, ui.drag_point);
					VectorCopy (ui.original_mins, ui.preview_mins); VectorCopy (ui.original_maxs, ui.preview_maxs);
					ui.start_x = ui.mouse_x; ui.start_y = ui.mouse_y;
					ui.drag = EDIT_DRAG_MOVE;
				}
			}
		}
		else if (!down && ui.drag == EDIT_DRAG_GIZMO)
		{
			EditorUI_UpdateGizmo (); EditorUI_FinishGizmo ();
			ui.drag = EDIT_DRAG_NONE;
		}
		else if (!down && (ui.drag == EDIT_DRAG_CREATE || ui.drag == EDIT_DRAG_MOVE || ui.drag == EDIT_DRAG_FACE ||
			ui.drag == EDIT_DRAG_EDGE || ui.drag == EDIT_DRAG_VERTEX || ui.drag == EDIT_DRAG_POINT || ui.drag == EDIT_DRAG_NODE))
		{
			Editor3D_UpdateDrag ();
			if (ui.drag == EDIT_DRAG_NODE) EditorUI_FinishNodeDrag ();
			else if (EditorUI_FinishGroupMove ()) { /* the whole selection moved, or the press was a click */ }
			else if (ui.drag == EDIT_DRAG_POINT && ui.api.point_set_origin && memcmp (ui.point_original, ui.point_preview, sizeof (vec3_t)))
				ui.api.point_set_origin (ui.api.context, ui.drag_index, ui.point_preview);
			else if (ui.drag == EDIT_DRAG_CREATE && ui.preview_maxs[0] > ui.preview_mins[0] && ui.preview_maxs[1] > ui.preview_mins[1])
				EditorUI_Create (ui.preview_mins, ui.preview_maxs);
			else if (ui.drag == EDIT_DRAG_MOVE && ui.api.set_bounds &&
				(memcmp (ui.preview_mins, ui.original_mins, sizeof (vec3_t)) || memcmp (ui.preview_maxs, ui.original_maxs, sizeof (vec3_t))))
				ui.api.set_bounds (ui.api.context, ui.drag_index, ui.preview_mins, ui.preview_maxs);
			else if (ui.drag == EDIT_DRAG_FACE && ui.face_distance != 0 && ui.api.sector_move_face)
			{
				char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
				vec3_t delta; VectorScale (ui.face_normal, ui.face_distance, delta);
				if (!ui.api.sector_move_face (ui.api.context, ui.drag_index, ui.sector_face, delta))
					EditorUI_FallbackError (old_status, "Face move rejected; it must preserve valid sectors and portals");
			}
			else if (ui.drag == EDIT_DRAG_EDGE && (ui.edge_delta[0] != 0 || ui.edge_delta[1] != 0 || ui.edge_delta[2] != 0) && ui.api.sector_move_edges)
			{
				int sectors[EDITOR3D_MAX_SELECTED_EDGES], faces[EDITOR3D_MAX_SELECTED_EDGES], edges[EDITOR3D_MAX_SELECTED_EDGES];
				for (int i = 0; i < ui.selected_edge_count; ++i)
				{ sectors[i] = ui.selected_edges[i].sector; faces[i] = ui.selected_edges[i].face; edges[i] = ui.selected_edges[i].edge; }
				if (!ui.api.sector_move_edges (ui.api.context, sectors, faces, edges, ui.selected_edge_count, ui.edge_delta))
					EditorUI_SetStatus ("Edge move rejected; it must preserve valid sectors and portals");
				ui.edge_delta[0] = ui.edge_delta[1] = ui.edge_delta[2] = 0;
			}
			else if (ui.drag == EDIT_DRAG_VERTEX && (memcmp (ui.vertex_origin, ui.vertex_preview, sizeof (vec3_t)) || (ui.vertex_snap && ui.api.sector_merge_vertex)) && (ui.api.sector_set_vertex || (ui.vertex_snap && ui.api.sector_merge_vertex)))
			{
				char old_status[256]; q_strlcpy (old_status, EditorUI_SessionStatus (), sizeof (old_status));
				qboolean ok = ui.vertex_snap && ui.api.sector_merge_vertex ?
					ui.api.sector_merge_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, ui.vertex_snap_sector, ui.vertex_snap_vertex) :
					ui.api.sector_set_vertex (ui.api.context, ui.drag_index, ui.sector_vertex, ui.vertex_preview);
				if (!ok)
					EditorUI_FallbackError (old_status, "Vertex move rejected; it must preserve valid sectors and portals");
				else
				{
					EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection ();
					EditorUI_ClearPendingPortal ();
				}
			}
			ui.drag = EDIT_DRAG_NONE;
			ui.vertex_snap = false;
		}
		if (!down && ui.face_press.valid)
		{
			qboolean click = !ui.face_press_dragged && EditorUI_InViewport (ui.mouse_x, ui.mouse_y) && Editor3D_SameFaceClickView (&ui.face_press) &&
				ui.face_press.sector == EditorUI_Selected () && ui.face_press.face == ui.sector_face;
			if (click && ui.face_press_cycle)
			{
				vec3_t point; int polygon = -1, face = -1;
				int sector = Editor3D_Pick (ui.mouse_x, ui.mouse_y, point, &polygon, &face, EDIT_PICK_NEXT);
				if (sector >= 0) EditorUI_SelectFaceOnly (sector, face);
				else click = false;
			}
			if (click) Editor3D_SaveFaceClick (&ui.last_face_click, ui.mouse_x, ui.mouse_y, EditorUI_Selected (), ui.sector_face);
			else ui.last_face_click.valid = false;
			ui.face_press.valid = false;
		}
		return true;
	}
	return true;
}
static int Editor3D_Clip2D (float input[][3], int count, float output[][3], int axis, float edge, qboolean greater)
{
	int out = 0;
	for (int i = 0; i < count; ++i)
	{
		float *a = input[i], *b = input[(i + 1) % count];
		qboolean inside_a = greater ? a[axis] >= edge : a[axis] <= edge;
		qboolean inside_b = greater ? b[axis] >= edge : b[axis] <= edge;
		if (inside_a && out < EDITOR3D_MAX_CLIPPED) { memcpy (output[out++], a, sizeof (output[0])); }
		if (inside_a != inside_b && out < EDITOR3D_MAX_CLIPPED)
		{
			float t = (edge - a[axis]) / (b[axis] - a[axis]);
			for (int component = 0; component < 3; ++component)
				output[out][component] = a[component] + t * (b[component] - a[component]);
			++out;
		}
	}
	return out;
}
static qboolean Editor3D_ProjectFace (const vec3_t *points, int count, qboolean selected, editor3d_polygon_t *poly)
{
	if (count < 3 || count > EDITOR3D_MAX_FACE) return false;
	vec3_t f, r, u, view[EDITOR3D_MAX_CLIPPED], clipped[EDITOR3D_MAX_CLIPPED];
	Editor3D_Basis (f, r, u);
	for (int i = 0; i < count; ++i)
	{
		vec3_t delta; VectorSubtract (points[i], ui.camera, delta);
		view[i][0] = DotProduct (delta, r); view[i][1] = DotProduct (delta, u); view[i][2] = DotProduct (delta, f);
	}
	int n = 0;
	for (int i = 0; i < count; ++i)
	{
		float *a = view[i], *b = view[(i + 1) % count];
		qboolean inside_a = a[2] >= EDITOR3D_NEAR, inside_b = b[2] >= EDITOR3D_NEAR;
		if (inside_a && n < EDITOR3D_MAX_CLIPPED) { VectorCopy (a, clipped[n]); ++n; }
		if (inside_a != inside_b && n < EDITOR3D_MAX_CLIPPED)
		{
			float t = (EDITOR3D_NEAR - a[2]) / (b[2] - a[2]);
			for (int j = 0; j < 3; ++j) clipped[n][j] = a[j] + t * (b[j] - a[j]);
			++n;
		}
	}
	if (n < 3) return false;
	float a2[EDITOR3D_MAX_CLIPPED][3], b2[EDITOR3D_MAX_CLIPPED][3];
	for (int i = 0; i < n; ++i)
	{
		a2[i][0] = EditorUI_CenterX () + clipped[i][0] * Editor3D_Focal () / clipped[i][2];
		a2[i][1] = EditorUI_CenterY () - clipped[i][1] * Editor3D_Focal () / clipped[i][2];
		/* Screen-space interpolation of reciprocal view depth is linear. */
		a2[i][2] = EDITOR3D_NEAR / clipped[i][2];
	}
	n = Editor3D_Clip2D (a2, n, b2, 0, EditorUI_Left (), true); if (n < 3) return false;
	n = Editor3D_Clip2D (b2, n, a2, 0, EditorUI_Right (), false); if (n < 3) return false;
	n = Editor3D_Clip2D (a2, n, b2, 1, EditorUI_Top (), true); if (n < 3) return false;
	n = Editor3D_Clip2D (b2, n, a2, 1, EditorUI_Bottom (), false); if (n < 3) return false;
	vec3_t e1, e2, normal;
	VectorSubtract (points[1], points[0], e1); VectorSubtract (points[2], points[0], e2); CrossProduct (e1, e2, normal);
	float len = sqrtf (DotProduct (normal, normal));
	float light = len > 0.0001f ? fabsf ((normal[0] * 0.35f + normal[1] * 0.45f + normal[2] * 0.82f) / len) : 0.5f;
	poly->color = light > 0.7f ? 106 : light > 0.4f ? 102 : 98;
	poly->light = light; poly->picture = NULL; poly->world_count = 0;
	poly->count = n; poly->selected = selected;
	memcpy (poly->xyz, a2, n * sizeof (a2[0]));
	return true;
}
static void Editor3D_Line (cb_context_t *cbx, const float a[3], const float b[3], int color)
{
	float dx = b[0] - a[0], dy = b[1] - a[1], len = sqrtf (dx * dx + dy * dy);
	if (len < 0.01f) return;
	float nx = -dy / len, ny = dx / len;
	/* Move lines a tiny relative amount toward the camera to avoid z-fighting
	 * with their own face. Their depth test still hides occluded edges. */
	float za = q_min (1.0f, a[2] * 1.00001f), zb = q_min (1.0f, b[2] * 1.00001f);
	float v[4][3] = {{a[0] + nx, a[1] + ny, za}, {b[0] + nx, b[1] + ny, zb},
		{b[0] - nx, b[1] - ny, zb}, {a[0] - nx, a[1] - ny, za}};
	Draw_EditorPolygonDepth (cbx, (const float (*)[3])v, 4, color, 1, false);
}
/* Clip a true source edge before projection. Unlike outlining the clipped
 * render triangles, this never adds triangulation or viewport-clip edges. */
static qboolean Editor3D_ProjectEdge (const vec3_t start, const vec3_t end, float out[2][3])
{
	vec3_t f, r, u, view[2]; const float *points[2] = {start, end};
	Editor3D_Basis (f, r, u);
	for (int i = 0; i < 2; ++i)
	{
		vec3_t delta; VectorSubtract (points[i], ui.camera, delta);
		view[i][0] = DotProduct (delta, r); view[i][1] = DotProduct (delta, u); view[i][2] = DotProduct (delta, f);
	}
	if (view[0][2] < EDITOR3D_NEAR && view[1][2] < EDITOR3D_NEAR) return false;
	if (view[0][2] < EDITOR3D_NEAR || view[1][2] < EDITOR3D_NEAR)
	{
		int behind = view[0][2] < EDITOR3D_NEAR ? 0 : 1, front = 1 - behind;
		float t = (EDITOR3D_NEAR - view[behind][2]) / (view[front][2] - view[behind][2]);
		for (int i = 0; i < 3; ++i) view[behind][i] += t * (view[front][i] - view[behind][i]);
	}
	for (int i = 0; i < 2; ++i)
	{
		out[i][0] = EditorUI_CenterX () + view[i][0] * Editor3D_Focal () / view[i][2];
		out[i][1] = EditorUI_CenterY () - view[i][1] * Editor3D_Focal () / view[i][2];
		out[i][2] = q_min (1.0f, EDITOR3D_NEAR / view[i][2]);
	}
	/* Clip in screen space, including interpolated reciprocal depth. */
	float lo = 0, hi = 1;
	for (int axis = 0; axis < 2; ++axis)
	{
		float min = axis ? EditorUI_Top () : EditorUI_Left (), max = axis ? EditorUI_Bottom () : EditorUI_Right ();
		float delta = out[1][axis] - out[0][axis];
		if (fabsf (delta) < 0.000001f) { if (out[0][axis] < min || out[0][axis] > max) return false; continue; }
		float a = (min - out[0][axis]) / delta, b = (max - out[0][axis]) / delta;
		if (a > b) { float tmp = a; a = b; b = tmp; }
		lo = q_max (lo, a); hi = q_min (hi, b); if (lo > hi) return false;
	}
	for (int axis = 0; axis < 3; ++axis)
	{
		float start_value = out[0][axis], delta = out[1][axis] - start_value;
		out[0][axis] = start_value + lo * delta; out[1][axis] = start_value + hi * delta;
	}
	return true;
}
/* The source-face edge nearest the pointer within the click radius. */
static int Editor3D_NearestEdge (int x, int y, int *sector_out, int *face_out, int *edge_out, vec3_t origin)
{
	*sector_out = *face_out = *edge_out = -1;
	if (!ui.api.brush_count || !ui.api.brush_face_count || !ui.api.sector_face_id || !ui.api.sector_source_face_vertices) return 0;
	const int brushes = ui.api.brush_count (ui.api.context);
	vec3_t forward, right, up; Editor3D_Basis (forward, right, up);
	float best = EDITOR3D_CLICK_RADIUS * EDITOR3D_CLICK_RADIUS, best_depth = FLT_MAX;
	for (int sector = 0; sector < brushes; ++sector)
	{
		const int faces = ui.api.brush_face_count (ui.api.context, sector);
		if (faces <= 0) continue;
		qboolean *seen = calloc ((size_t)faces, sizeof (*seen));
		if (!seen) continue;
		for (int display = 0; display < faces; ++display)
		{
			const int source = ui.api.sector_face_id (ui.api.context, sector, display);
			if (source < 0 || source >= faces || seen[source]) continue;
			seen[source] = true;
			int n = ui.api.sector_source_face_vertices (ui.api.context, sector, source, NULL, 0);
			if (n < 3 || n > EDITOR3D_MAX_FACE) continue;
			vec3_t verts[EDITOR3D_MAX_FACE];
			if (ui.api.sector_source_face_vertices (ui.api.context, sector, source, verts, n) != n) continue;
			for (int edge = 0; edge < n; ++edge)
			{
				const vec3_t *a = &verts[edge], *b = &verts[(edge + 1) % n];
				float line[2][3];
				if (!Editor3D_ProjectEdge (*a, *b, line)) continue;
				float vx = line[1][0] - line[0][0], vy = line[1][1] - line[0][1];
				float length = vx * vx + vy * vy;
				float t = length > 1e-6f ? ((x - line[0][0]) * vx + (y - line[0][1]) * vy) / length : 0.0f;
				t = CLAMP (0.0f, t, 1.0f);
				float dx = x - (line[0][0] + t * vx), dy = y - (line[0][1] + t * vy);
				float distance = dx * dx + dy * dy;
				if (distance > best + 0.01f) continue;
				vec3_t midpoint, delta;
				for (int k = 0; k < 3; ++k) midpoint[k] = ((*a)[k] + (*b)[k]) * 0.5f;
				VectorSubtract (midpoint, ui.camera, delta);
				float depth = DotProduct (delta, forward);
				if (depth < EDITOR3D_NEAR) continue;
				if (distance < best - 0.01f || (distance <= best + 0.01f && depth < best_depth))
				{
					best = distance; best_depth = depth;
					*sector_out = sector; *face_out = source; *edge_out = edge;
					VectorCopy (midpoint, origin);
				}
			}
		}
		free (seen);
	}
	return *sector_out >= 0;
}
static qboolean Editor3D_ProjectPoint (const vec3_t point, float screen[3])
{
	vec3_t forward, right, up, delta; Editor3D_Basis (forward, right, up);
	VectorSubtract (point, ui.camera, delta);
	float z = DotProduct (delta, forward);
	if (z < EDITOR3D_NEAR) return false;
	screen[0] = EditorUI_CenterX () + DotProduct (delta, right) * Editor3D_Focal () / z;
	screen[1] = EditorUI_CenterY () - DotProduct (delta, up) * Editor3D_Focal () / z;
	screen[2] = EDITOR3D_NEAR / z; return true;
}
static void Editor3D_DrawKnife (cb_context_t *cbx)
{
	float a[3], b[3];
	qboolean start_visible = ui.knife_pending && Editor3D_ProjectPoint (ui.knife_start, a);
	qboolean end_visible = ui.knife_preview_valid && Editor3D_ProjectPoint (ui.knife_preview, b);
	if (start_visible && end_visible) Editor3D_Line (cbx, a, b, 111);
	for (int i = 0; i < 2; ++i)
	{
		if ((i == 0 && !start_visible) || (i == 1 && !end_visible)) continue;
		float *p = i == 0 ? a : b;
		float x0[3] = {p[0] - 5, p[1], p[2]}, x1[3] = {p[0] + 5, p[1], p[2]};
		float y0[3] = {p[0], p[1] - 5, p[2]}, y1[3] = {p[0], p[1] + 5, p[2]};
		Editor3D_Line (cbx, x0, x1, 111); Editor3D_Line (cbx, y0, y1, 111);
	}
}
static void Editor3D_DrawVertexMarker (cb_context_t *cbx, const vec3_t vertex, int color, const vec3_t forward, const vec3_t right, const vec3_t up)
{
	vec3_t delta; VectorSubtract (vertex, ui.camera, delta);
	float z = DotProduct (delta, forward);
	if (z < EDITOR3D_NEAR) return;
	float x = EditorUI_CenterX () + DotProduct (delta, right) * Editor3D_Focal () / z;
	float y = EditorUI_CenterY () - DotProduct (delta, up) * Editor3D_Focal () / z;
	if (x < EditorUI_Left () || x >= EditorUI_Right () || y < EditorUI_Top () || y >= EditorUI_Bottom ()) return;
	float depth = EDITOR3D_NEAR / z;
	float a[3] = {x - 4, y, depth}, b[3] = {x + 4, y, depth};
	float c[3] = {x, y - 4, depth}, d[3] = {x, y + 4, depth};
	Editor3D_Line (cbx, a, b, color); Editor3D_Line (cbx, c, d, color);
}
static void Editor3D_DrawVertices (cb_context_t *cbx, int sector)
{
	if (sector < 0 || !ui.api.sector_vertex_count || !ui.api.sector_vertex) return;
	vec3_t forward, right, up; Editor3D_Basis (forward, right, up);
	int count = ui.api.sector_vertex_count (ui.api.context, sector);
	for (int i = 0; i < count; ++i)
	{
		vec3_t vertex;
		if (!ui.api.sector_vertex (ui.api.context, sector, i, vertex)) continue;
		if (EditorUI_VertexMovesWithDrag (sector, i)) VectorCopy (ui.vertex_preview, vertex);
		Editor3D_DrawVertexMarker (cbx, vertex, EditorUI_VertexChosen (sector, i) ? 111 : 15, forward, right, up);
	}
	for (int i = 0; i < ui.selected_vertex_count; ++i)
	{
		const editor_vertex_ref_t *pick = &ui.selected_vertices[i];
		vec3_t vertex;
		if (pick->sector == sector || !ui.api.sector_vertex (ui.api.context, pick->sector, pick->vertex, vertex)) continue;
		Editor3D_DrawVertexMarker (cbx, vertex, 111, forward, right, up);
	}
}
/* What a click of the Select tool at a place on screen would pick: a point
 * entity before the volume behind it. */
static editor_item_t EditorUI_ItemAt (int px, int py)
{
	vec3_t position;
	if (!EditorUI_InViewport (px, py)) return (editor_item_t){EDITOR_ITEM_VOLUME, -1};
	if (ui.perspective)
	{
		int polygon = -1, face = -1;
		const int point = Editor3D_PickPoint (px, py, position);
		if (point >= 0) return (editor_item_t){EDITOR_ITEM_POINT, point};
		return (editor_item_t){EDITOR_ITEM_VOLUME, Editor3D_Pick ((float)px, (float)py, position, &polygon, &face, EDIT_PICK_NEAREST)};
	}
	float x, y; EditorUI_ScreenToWorld ((float)px, (float)py, &x, &y);
	const int point = EditorUI_PickPoint ((float)px, (float)py, position);
	if (point >= 0) return (editor_item_t){EDITOR_ITEM_POINT, point};
	return (editor_item_t){EDITOR_ITEM_VOLUME, EditorUI_Pick (x, y)};
}
/* The right button released where it was pressed. An item under the pointer
 * that is not selected becomes the selection, as in a file manager; then the
 * menu offers what can be done there. */
static void EditorUI_ContextClick (void)
{
	const float dx = ui.mouse_x - ui.context_x, dy = ui.mouse_y - ui.context_y;
	if (dx * dx + dy * dy > EDITOR3D_DRAG_THRESHOLD * EDITOR3D_DRAG_THRESHOLD) return; /* it panned or looked around */
	if ((!EditorUI_SectorMode () || ui.sector_mode == EDIT_SECTOR_VOLUME) && !EditorUI_BoxToolActive ())
	{
		const editor_item_t item = EditorUI_ItemAt (ui.mouse_x, ui.mouse_y);
		if (item.index >= 0 && !EditorUI_ItemSelected (item))
		{ EditorUI_SelectOnly (item); EditorUI_ClearPendingPortal (); EditorUI_ClearFaceSelection (); EditorUI_ClearVertexSelection (); }
	}
	EditorControls_OpenContextMenu (ui.mouse_x, ui.mouse_y);
}
qboolean EditorUI_RunActionAt (const editor_action_t *action, int x, int y)
{
	ui.place_override = true; ui.place_x = x; ui.place_y = y;
	const qboolean ran = EditorActions_Run (action);
	ui.place_override = false;
	return ran;
}
static void Editor3D_DrawPoints (cb_context_t *cbx)
{
	if (!ui.api.point_count || !ui.api.point_origin) return;
	int count = ui.api.point_count (ui.api.context);
	for (int i = 0; i < count; ++i)
	{
		vec3_t origin; float screen[3];
		if (!ui.api.point_origin (ui.api.context, i, origin)) continue;
		vec3_t moved;
		if (ui.drag == EDIT_DRAG_POINT && ui.drag_index == i) VectorCopy (ui.point_preview, origin);
		else if (EditorUI_MovesWithDrag (EDITOR_ITEM_POINT, i) && EditorUI_MoveDelta (moved)) VectorAdd (origin, moved, origin);
		editor_map_model_t model;qboolean is_model=ui.api.point_model && ui.api.point_model(ui.api.context,i,&model);
		int color = EditorUI_ShownSelected (EDITOR_ITEM_POINT, i) ? 15 : EditorUI_Hovered (EDITOR_ITEM_POINT, i) ? EDITOR_HOVER_COLOR : 111;
		vec3_t corners[8];
		if(is_model && EditorUI_ModelBounds(i,corners))
			for(unsigned corner=0;corner<8;++corner)for(unsigned axis=0;axis<3;++axis)if(!(corner&(1u<<axis)))
			{
				float edge[2][3];
				if(Editor3D_ProjectEdge(corners[corner],corners[corner|(1u<<axis)],edge))Editor3D_Line(cbx,edge[0],edge[1],color);
			}
		if (!Editor3D_ProjectPoint (origin, screen) || screen[0] < EditorUI_Left () + 6 || screen[0] >= EditorUI_Right () - 6 ||
			screen[1] < EditorUI_Top () + 6 || screen[1] >= EditorUI_Bottom () - 6) continue;
		float a[3] = {screen[0] - 5, screen[1], screen[2]}, b[3] = {screen[0] + 5, screen[1], screen[2]};
		float c[3] = {screen[0], screen[1] - 5, screen[2]}, d[3] = {screen[0], screen[1] + 5, screen[2]};
		Editor3D_Line (cbx, a, b, color); Editor3D_Line (cbx, c, d, color);
		if (is_model)
		{
			float e[3] = {screen[0]-5,screen[1]-5,screen[2]}, f[3] = {screen[0]+5,screen[1]+5,screen[2]};
			float g[3] = {screen[0]-5,screen[1]+5,screen[2]}, h[3] = {screen[0]+5,screen[1]-5,screen[2]};
			Editor3D_Line (cbx,e,f,color);Editor3D_Line (cbx,g,h,color);
			EditorUI_Text(cbx,screen[0]+8*EditorUI_Scale(),screen[1]-8*EditorUI_Scale(),model.model);
		}
	}
}
static qboolean Editor3D_Append (editor3d_polygon_t **polys, size_t *count, size_t *capacity, const vec3_t *verts, int n, qboolean selected, qboolean portal, qboolean source_outline)
{
	if (*count >= 131072) return false;
	if (*count == *capacity)
	{
		size_t next = *capacity ? *capacity * 2 : 128;
		editor3d_polygon_t *p = realloc (*polys, next * sizeof (*p));
		if (!p) return false;
		*polys = p; *capacity = next;
	}
	if (Editor3D_ProjectFace (verts, n, selected, &(*polys)[*count]))
	{
		(*polys)[*count].portal = portal; (*polys)[*count].hover = false;
		(*polys)[*count].source_outline = source_outline;
		++*count;
	}
	return true;
}
static void Editor3D_DrawSourceOutlines (cb_context_t *cbx, int brushes, int selected)
{
	if (!ui.api.brush_face_count || !ui.api.sector_face_id || !ui.api.sector_source_face_vertices) return;
	for (int sector = 0; sector < brushes; ++sector)
	{
		int faces = ui.api.brush_face_count (ui.api.context, sector);
		if (faces <= 0) continue;
		qboolean *seen = calloc ((size_t)faces, sizeof (*seen));
		if (!seen) continue;
		for (int face = 0; face < faces; ++face)
		{
			int source = ui.api.sector_face_id (ui.api.context, sector, face);
			if (source < 0 || source >= faces || seen[source]) continue;
			seen[source] = true;
			qboolean portal = ui.api.sector_face_is_portal && ui.api.sector_face_is_portal (ui.api.context, sector, source);
			qboolean highlight = ui.sector_mode == EDIT_SECTOR_VOLUME ? EditorUI_ShownSelected (EDITOR_ITEM_VOLUME, sector) :
				ui.sector_mode == EDIT_SECTOR_KNIFE ? source == ui.sector_face : EditorUI_FaceChosen (sector, source);
			const qboolean hover = EditorUI_Hovered (EDITOR_ITEM_VOLUME, sector);
			/* The edge tool needs every source edge visible to pick from. */
			const qboolean edge_mode = ui.sector_mode == EDIT_SECTOR_EDGE;
			if (!highlight && !portal && !hover && !edge_mode) continue;
			int n = ui.api.sector_source_face_vertices (ui.api.context, sector, source, NULL, 0);
			if (n < 3 || n > 65536) continue;
			vec3_t *verts = malloc ((size_t)n * sizeof (*verts));
			if (!verts) continue;
			if (ui.api.sector_source_face_vertices (ui.api.context, sector, source, verts, n) != n) { free (verts); continue; }
			vec3_t moved;
			if (EditorUI_MovesWithDrag (EDITOR_ITEM_VOLUME, sector) && EditorUI_MoveDelta (moved))
				for (int v = 0; v < n; ++v) for (int axis = 0; axis < 3; ++axis)
					verts[v][axis] += moved[axis];
			if (ui.drag == EDIT_DRAG_GIZMO && ui.sector_mode != EDIT_SECTOR_VOLUME)
				for (int v = 0; v < n; ++v) if (EditorUI_GizmoMovesVertex (sector, source, verts[v]))
					for (int axis = 0; axis < 3; ++axis) verts[v][axis] += ui.gizmo_delta[axis];
			if (ui.drag == EDIT_DRAG_FACE && sector == ui.drag_index && source == ui.sector_face)
				for (int v = 0; v < n; ++v) for (int axis = 0; axis < 3; ++axis)
					verts[v][axis] += ui.face_normal[axis] * ui.face_distance;
			qboolean vertex_deforming = false;
			if (ui.drag == EDIT_DRAG_VERTEX)
				for (int v = 0; v < n; ++v)
					if (EditorUI_FaceVertexMovesWithDrag (sector, source, v, false, verts[v]))
					{ VectorCopy (ui.vertex_preview, verts[v]); vertex_deforming = true; }
			for (int v = 0; v < n; ++v)
			{
				editor_edge_range_t ranges[129] = {{0,1}};
				qboolean explicit_face = (highlight || edge_mode) &&
					(ui.sector_mode == EDIT_SECTOR_FACE || ui.sector_mode == EDIT_SECTOR_EDGE || ui.sector_mode == EDIT_SECTOR_KNIFE);
				qboolean deforming = vertex_deforming || (sector == ui.drag_index && ui.drag == EDIT_DRAG_FACE);
				int nranges = portal && !explicit_face && !deforming ? EditorUI_PortalEdgeRanges (sector, source, v, ranges) : 1;
				for (int r = 0; r < nranges; ++r)
				{
					vec3_t a, b; float line[2][3];
					for (int k = 0; k < 3; ++k)
					{
						float delta = verts[(v + 1) % n][k] - verts[v][k];
						a[k] = verts[v][k] + delta * ranges[r].first;
						b[k] = verts[v][k] + delta * ranges[r].last;
					}
					if (Editor3D_ProjectEdge (a, b, line)) Editor3D_Line (cbx, line[0], line[1], highlight ? 15 : hover ? EDITOR_HOVER_COLOR : 111);
				}
			}
			free (verts);
		}
		free (seen);
	}
}
/* Give a face its material's picture, if the 3D view is showing materials
 * and the picture is ready; until then it is drawn in its flat colour. */
static void Editor3D_Texture (editor3d_polygon_t *poly, int sector, int source, const vec3_t *verts, int n)
{
	int tile[2] = {0, 0};
	if (ui.flat_faces || !ui.api.sector_face_material || !ui.api.material_picture || n < 3 || n > EDITOR3D_MAX_FACE) return;
	const char *material = ui.api.sector_face_material (ui.api.context, sector, source);
	void *picture = material ? ui.api.material_picture (ui.api.context, material, &tile[0], &tile[1]) : NULL;
	if (!picture || tile[0] <= 0 || tile[1] <= 0) return;
	/* A prop that can move is compiled around the middle of its bounds, and
	 * carries its pictures with it; everything else is laid from the world's
	 * origin. */
	vec3_t origin = {0, 0, 0}, mins, maxs, moved;
	const int type = ui.api.sector_prop_type ? ui.api.sector_prop_type (ui.api.context, sector) : 0;
	if ((type == 2 || type == 3) && ui.api.brush_bounds && /* a dynamic or a movable prop */
		ui.api.brush_bounds (ui.api.context, sector, mins, maxs))
	{
		for (int axis = 0; axis < 3; ++axis) origin[axis] = (mins[axis] + maxs[axis]) * 0.5f;
		if (EditorUI_MovesWithDrag (EDITOR_ITEM_VOLUME, sector) && EditorUI_MoveDelta (moved)) VectorAdd (origin, moved, origin);
	}
	double alignment[EDITOR_UI_ALIGNMENT_VALUES];
	const qboolean aligned = ui.api.sector_face_alignment && ui.api.sector_face_alignment (ui.api.context, sector, source, alignment);
	vec3_t e1, e2, normal;
	VectorSubtract (verts[1], verts[0], e1); VectorSubtract (verts[2], verts[0], e2); CrossProduct (e1, e2, normal);
	for (int v = 0; v < n; ++v)
	{
		vec3_t local; VectorSubtract (verts[v], origin, local);
		VectorCopy (verts[v], poly->world[v]);
		EditorMaterials_WorldUV (normal, local, aligned ? alignment : NULL, tile[0], tile[1], poly->st[v]);
	}
	poly->picture = picture; poly->world_count = n;
}
/* The chosen edges, bright over the edge tool's dim wireframe; during a drag
 * they follow the pending movement. */
static void Editor3D_DrawSelectedEdges (cb_context_t *cbx)
{
	if (ui.sector_mode != EDIT_SECTOR_EDGE || !ui.api.sector_source_face_vertices) return;
	for (int i = 0; i < ui.selected_edge_count; ++i)
	{
		const int sector = ui.selected_edges[i].sector, face = ui.selected_edges[i].face, edge = ui.selected_edges[i].edge;
		int n = ui.api.sector_source_face_vertices (ui.api.context, sector, face, NULL, 0);
		vec3_t verts[EDITOR3D_MAX_FACE];
		if (n < 3 || n > EDITOR3D_MAX_FACE || edge < 0 || edge >= n ||
			ui.api.sector_source_face_vertices (ui.api.context, sector, face, verts, n) != n) continue;
		vec3_t a, b;
		VectorCopy (verts[edge], a); VectorCopy (verts[(edge + 1) % n], b);
		if (ui.drag == EDIT_DRAG_EDGE)
			for (int k = 0; k < 3; ++k) { a[k] += ui.edge_delta[k]; b[k] += ui.edge_delta[k]; }
		else if (ui.drag == EDIT_DRAG_GIZMO)
			for (int k = 0; k < 3; ++k) { a[k] += ui.gizmo_delta[k]; b[k] += ui.gizmo_delta[k]; }
		float line[2][3];
		const qboolean sharp = ui.api.sector_edge_sharp && ui.api.sector_edge_sharp (ui.api.context, sector, face, edge);
		if (Editor3D_ProjectEdge (a, b, line)) Editor3D_Line (cbx, line[0], line[1], sharp ? 79 : 15);
	}
}
static void Editor3D_Draw (cb_context_t *cbx)
{
	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
	Draw_Fill (cbx, 0, 0, glwidth, glheight, 0, 1);
	EditorUI_FillClipped (cbx, EditorUI_Left (), EditorUI_Top (), EditorUI_Right () - EditorUI_Left (), EditorUI_Bottom () - EditorUI_Top (), 8, 1);
	Draw_EditorClearDepth (cbx);
	editor3d_polygon_t *polys = NULL; size_t count = 0, capacity = 0;
	int selected = EditorUI_Selected ();
	int brushes = ui.api.brush_count ? ui.api.brush_count (ui.api.context) : 0;
	qboolean sectors = EditorUI_SectorMode ();
	if (ui.api.brush_face_count && ui.api.brush_face_vertices)
	{
		for (int i = 0; i < brushes; ++i)
		{
			int faces = ui.api.brush_face_count (ui.api.context, i);
			for (int face = 0; face < faces; ++face)
			{
				int source = sectors && ui.api.sector_face_id ? ui.api.sector_face_id (ui.api.context, i, face) : face;
				if (source < 0) continue;
				qboolean portal = sectors && ui.api.sector_face_is_portal && ui.api.sector_face_is_portal (ui.api.context, i, source);
				qboolean highlight = !sectors || ui.sector_mode == EDIT_SECTOR_VOLUME ? EditorUI_ShownSelected (EDITOR_ITEM_VOLUME, i) :
					ui.sector_mode == EDIT_SECTOR_KNIFE ? source == ui.sector_face : EditorUI_FaceChosen (i, source);
				vec3_t verts[EDITOR3D_MAX_FACE];
				int n = ui.api.brush_face_vertices (ui.api.context, i, face, verts, EDITOR3D_MAX_FACE);
				if (n < 3 || n > EDITOR3D_MAX_FACE) continue;
				vec3_t moved;
				if (EditorUI_MovesWithDrag (EDITOR_ITEM_VOLUME, i) && EditorUI_MoveDelta (moved))
					for (int v = 0; v < n; ++v) for (int axis = 0; axis < 3; ++axis)
						verts[v][axis] += moved[axis];
				if (ui.drag == EDIT_DRAG_GIZMO && ui.sector_mode != EDIT_SECTOR_VOLUME)
					for (int v = 0; v < n; ++v) if (EditorUI_GizmoMovesVertex (i, source, verts[v]))
						for (int axis = 0; axis < 3; ++axis) verts[v][axis] += ui.gizmo_delta[axis];
				if (ui.drag == EDIT_DRAG_FACE && i == ui.drag_index && source == ui.sector_face)
					for (int v = 0; v < n; ++v) for (int axis = 0; axis < 3; ++axis)
						verts[v][axis] += ui.face_normal[axis] * ui.face_distance;
				if (ui.drag == EDIT_DRAG_VERTEX)
					for (int v = 0; v < n; ++v)
						if (EditorUI_FaceVertexMovesWithDrag (i, face, v, true, verts[v])) VectorCopy (ui.vertex_preview, verts[v]);
				const size_t before = count;
				if (!Editor3D_Append (&polys, &count, &capacity, verts, n, highlight, portal,
					sectors && ui.api.sector_face_id && ui.api.sector_source_face_vertices)) break;
				if (count > before) polys[before].hover = EditorUI_Hovered (EDITOR_ITEM_VOLUME, i);
				if (count > before && sectors) Editor3D_Texture (&polys[before], i, source, verts, n);
			}
		}
	}
	if (ui.drag == EDIT_DRAG_CREATE && ui.preview_maxs[0] > ui.preview_mins[0] && ui.preview_maxs[1] > ui.preview_mins[1])
	{
		vec3_t verts[8];
		for (int i = 0; i < 8; ++i)
			for (int axis = 0; axis < 3; ++axis) verts[i][axis] = (i & (1 << axis)) ? ui.preview_maxs[axis] : ui.preview_mins[axis];
		static const int indices[6][4] = {{0,2,3,1},{4,5,7,6},{0,1,5,4},{2,6,7,3},{0,4,6,2},{1,3,7,5}};
		for (int face = 0; face < 6; ++face)
		{
			vec3_t quad[4]; for (int k = 0; k < 4; ++k) VectorCopy (verts[indices[face][k]], quad[k]);
			Editor3D_Append (&polys, &count, &capacity, quad, 4, true, false, false);
		}
	}
	qboolean selected_face_overlay = sectors && (ui.sector_mode == EDIT_SECTOR_FACE || ui.sector_mode == EDIT_SECTOR_KNIFE);
	size_t textured = 0;
	for (size_t i = 0; i < count; ++i)
	{
		if (polys[i].portal) continue;
		if (polys[i].picture) ++textured;
		else Draw_EditorPolygonDepth (cbx, (const float (*)[3])polys[i].xyz, polys[i].count, polys[i].color, 1, true);
	}
	/* Faces with a picture are drawn from where they are in the world, by
	 * the projection the models use, whose depth agrees with the rest. */
	if (textured)
	{
		vec3_t forward, right, up; Editor3D_Basis (forward, right, up);
		editor_model_view_t view;
		const qboolean projected = EditorModelPreview_Perspective (&view, glwidth, glheight, (int)EditorUI_Left (), (int)EditorUI_Top (),
			(int)EditorUI_Right (), (int)EditorUI_Bottom (), ui.camera, forward, right, up, Editor3D_Focal ());
		const int rect[4] = {(int)EditorUI_Left (), (int)EditorUI_Top (), (int)EditorUI_Right (), (int)EditorUI_Bottom ()};
		if (projected) Draw_EditorWorldBegin (cbx, view.projection, rect);
		for (size_t i = 0; i < count; ++i)
		{
			if (polys[i].portal || !polys[i].picture) continue;
			if (!projected) { Draw_EditorPolygonDepth (cbx, (const float (*)[3])polys[i].xyz, polys[i].count, polys[i].color, 1, true); continue; }
			const float shade = EDITOR3D_TEXTURE_SHADE + (1 - EDITOR3D_TEXTURE_SHADE) * polys[i].light, rgb[3] = {shade, shade, shade};
			Draw_EditorWorldPolygon (cbx, polys[i].picture, (const float (*)[3])polys[i].world, (const float (*)[2])polys[i].st, polys[i].world_count, rgb);
		}
		if (projected) Draw_EditorWorldEnd (cbx);
	}
	/* Coplanar sector faces can be submitted in either order. Overlay the
	 * selected face after opaque geometry, with depth testing and no depth
	 * writes, so it stays visible without drawing through nearer surfaces. */
	EditorUI_DrawModels (cbx);
	/* The face chosen with the face or knife tool is painted solid while it
	 * is a flat colour. A selected volume is only tinted, so that its faces
	 * keep their shading and it still reads as a shape, from inside as well. */
	for (size_t i = 0; i < count; ++i)
		if (polys[i].selected && !polys[i].portal)
		{
			float highlighted[EDITOR3D_MAX_CLIPPED][3];
			for (int v = 0; v < polys[i].count; ++v)
			{
				highlighted[v][0] = polys[i].xyz[v][0]; highlighted[v][1] = polys[i].xyz[v][1];
				highlighted[v][2] = q_min (1.0f, polys[i].xyz[v][2] * 1.00001f);
			}
			/* A face shown with its material is washed too, so that what is being put on it or aligned can be seen. */
			Draw_EditorPolygonDepth (cbx, (const float (*)[3])highlighted, polys[i].count, 111,
				selected_face_overlay && !polys[i].picture ? 1 : EDITOR3D_SELECTION_TINT, false);
		}
	/* Draw outlines after every opaque face so later geometry can occlude them. */
	for (size_t i = 0; i < count; ++i)
	{
		if (!polys[i].source_outline && (polys[i].selected || polys[i].portal || polys[i].hover))
			for (int j = 0; j < polys[i].count; ++j)
				Editor3D_Line (cbx, polys[i].xyz[j], polys[i].xyz[(j + 1) % polys[i].count],
					polys[i].selected ? 15 : polys[i].hover ? EDITOR_HOVER_COLOR : 111);
	}
	if (sectors) Editor3D_DrawSourceOutlines (cbx, brushes, selected);
	if (sectors) Editor3D_DrawSelectedEdges (cbx);
	free (polys);
	if (sectors && ui.sector_mode == EDIT_SECTOR_VERTEX) Editor3D_DrawVertices (cbx, selected);
	if (sectors && ui.sector_mode == EDIT_SECTOR_KNIFE) Editor3D_DrawKnife (cbx);
	Editor3D_DrawPoints (cbx);
	Editor3D_DrawNodeMarkers (cbx);
}
