/* Orthographic viewport regression: reuse the existing headless editor stubs
 * while exercising front/right interactions independently of the main suite. */
#define main editor_original_ui_test_main
#include "editor_ui_test.c"
#include "editor_controls.h"
#include "editor_dialogs.h"
#include "editor_node_ui.h"
#include "editor_node_inspector.h"
#undef main

static void Key (int key)
{
	Click (key, true); Click (key, false);
}
static void View (int key)
{
	Key (key); EditorUI_Draw (NULL);
}
static void ExpectNear (float a, float b)
{
	if (fabsf (a - b) > 0.02f) fprintf (stderr, "expected %.3f, got %.3f\n", b, a);
	assert (fabsf (a - b) <= 0.02f);
}
static void Pixel (float h, float v, int *x, int *y)
{
	float sx, sy; EditorUI_WorldToScreen (h, v, &sx, &sy);
	*x = (int)lroundf (sx); *y = (int)lroundf (sy);
}
static vec3_t ortho_vertex;
static vec3_t ortho_target;
static int ortho_vertex_moves, ortho_vertex_merges;
static qboolean ortho_snap, ortho_hidden_alias;
static qboolean inspector_test_enabled, inspector_collision;
static int inspector_changes;
static char inspector_script[256];
static int inspector_script_changes;
static const char *InspectorScript (void *ctx) { (void)ctx; return inspector_script; }
static qboolean InspectorSetScript (void *ctx, const char *path)
{ (void)ctx; q_strlcpy (inspector_script, path, sizeof (inspector_script)); ++inspector_script_changes; ++sector_revision; return true; }
static qboolean InspectorCollision (void *ctx, int sector)
{ (void)ctx; assert (sector == 0); return inspector_collision; }
static qboolean InspectorSetCollision (void *ctx, int sector, qboolean enabled)
{ (void)ctx; assert (sector == 0); inspector_collision = enabled; ++inspector_changes; ++sector_revision; return true; }
static int OrthoVertexCount (void *ctx, int sector)
{ (void)ctx; return count && (sector == 0 || (sector == 1 && ortho_snap)) ? 1 : 0; }
static qboolean OrthoVertex (void *ctx, int sector, int vertex, vec3_t position)
{ (void)ctx; if (vertex != 0 || !count || (sector != 0 && !(sector == 1 && ortho_snap))) return false; VectorCopy (sector ? ortho_target : ortho_vertex, position); return true; }
static qboolean OrthoMoveVertex (void *ctx, int sector, int vertex, const vec3_t position)
{ (void)ctx; assert (sector == 0 && vertex == 0); VectorCopy (position, ortho_vertex); ++ortho_vertex_moves; return true; }
static qboolean OrthoMergeVertex (void *ctx, int sector, int vertex, int target_sector, int target_vertex)
{ (void)ctx; assert (sector == 0 && vertex == 0 && target_sector == 1 && target_vertex == 0); ++ortho_vertex_merges; return true; }
static qboolean OrthoSameAxis (void *ctx, int sector, int vertex, int target_sector, int target_vertex, int axis)
{
	(void)ctx; assert (sector == 0 && vertex == 0 && target_sector == 1 && target_vertex == 0 && axis >= 0 && axis < 3);
	return !ortho_hidden_alias && ortho_vertex[axis] == ortho_target[axis];
}
static void InitOrtho (void)
{
	editor_ui_adapter_t api = {0};
	api.brush_count = BrushCount; api.brush_bounds = Bounds; api.selected = Selected; api.select = SelectWithPoints;
	api.brush_face_count = FaceCount; api.brush_face_vertices = FaceVertices;
	api.create_box = Create; api.set_bounds = SetBounds; api.remove_selected = Remove; api.place_spawn = Place;
	api.action = Action; api.status = SessionStatus;
	api.sector_mode = SectorMode; api.sector_revision = SectorRevision; api.sector_face_id = SectorFaceId;
	api.sector_source_face_vertices = SourceFaceVertices; api.sector_face_is_portal = FacePortal;
	api.sector_vertex_count = OrthoVertexCount; api.sector_vertex = OrthoVertex; api.sector_set_vertex = OrthoMoveVertex;
	api.sector_merge_vertex = OrthoMergeVertex;
	api.sector_vertex_same_axis = OrthoSameAxis;
	api.point_count = PointCount; api.point_origin = PointOrigin; api.point_selected = PointSelected;
	api.point_select = PointSelect; api.point_create_light = PointCreate; api.point_set_origin = PointMove;
	api.point_remove = PointRemove; api.duplicate_selected = DuplicateSelected;
	api.sector_prop_type = PropType; api.sector_set_prop_type = SetPropType; api.sector_create_prop = CreateProp;
	if (inspector_test_enabled) { api.sector_collision_enabled = InspectorCollision; api.sector_set_collision_enabled = InspectorSetCollision;
		api.world_script = InspectorScript; api.set_world_script = InspectorSetScript; }
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api);
	const vec3_t origin = {11, 23, 37}; EditorUI_Focus (origin); EditorUI_SetActive (true);
	count = 0; selected = test_point_selected = -1; test_point_count = 0; test_point_moves = 0; ortho_snap = ortho_hidden_alias = false;
	sector_document = true; crossing_faces = clipping_face = coincident_faces = false;
}
static void TestViewCycleAndProjection (void)
{
	InitOrtho ();
	/* TAB should visit the three actual planes and return to perspective. */
	Key (K_TAB); assert (EditorUI_GetView () == EDITOR_VIEW_TOP); float h, v, x, y;
	EditorUI_ScreenToWorld (320, 248, &h, &v); ExpectNear (h, 11); ExpectNear (v, 23);
	Key (K_TAB); assert (EditorUI_GetView () == EDITOR_VIEW_FRONT); EditorUI_ScreenToWorld (320, 248, &h, &v); ExpectNear (h, 11); ExpectNear (v, 37);
	Key (K_TAB); assert (EditorUI_GetView () == EDITOR_VIEW_RIGHT); EditorUI_ScreenToWorld (320, 248, &h, &v); ExpectNear (h, 23); ExpectNear (v, 37);
	EditorUI_WorldToScreen (55, 69, &x, &y); EditorUI_ScreenToWorld (x, y, &h, &v); ExpectNear (h, 55); ExpectNear (v, 69);
	Key (K_TAB); assert (EditorUI_GetView () == EDITOR_VIEW_PERSPECTIVE);
	camera_x = camera_y = -9999; EditorUI_Draw (NULL); assert (camera_x != -9999 && camera_y != -9999);
	/* Shortcuts reach the same views independently of current mode. */
	View ('2'); EditorUI_ScreenToWorld (320, 248, &h, &v); ExpectNear (h, 11); ExpectNear (v, 37);
	View ('3'); EditorUI_ScreenToWorld (320, 248, &h, &v); ExpectNear (h, 23); ExpectNear (v, 37);
	View ('1'); EditorUI_ScreenToWorld (320, 248, &h, &v); ExpectNear (h, 11); ExpectNear (v, 23);
	View ('4'); camera_x = -9999; EditorUI_Draw (NULL); assert (camera_x != -9999);
}
static void TestPointDrag (int key, int horizontal, int vertical, int hidden)
{
	InitOrtho (); View (key);
	test_point_count = 1; test_point_selected = -1;
	for (int i = 0; i < 3; ++i) test_points[0][i] = 0;
	test_points[0][horizontal] = 16; test_points[0][vertical] = 48; test_points[0][hidden] = 3.25f;
	int x, y; Pixel (16, 48, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); assert (test_point_selected == 0);
	Mouse (x + 32, y - 16); Click (K_MOUSE1, false);
	assert (test_point_moves == 1); ExpectNear (test_points[0][horizontal], 48);
	ExpectNear (test_points[0][vertical], 64); ExpectNear (test_points[0][hidden], 3.25f);
	Key (K_PGUP); assert (test_point_moves == 2); ExpectNear (test_points[0][hidden], 19.25f);
	ExpectNear (test_points[0][horizontal], 48); ExpectNear (test_points[0][vertical], 64);
}
static void TestSectorMove (int key, int horizontal, int vertical, int hidden)
{
	InitOrtho (); View (key); count = 1; selected = -1; test_point_count = 0;
	for (int i = 0; i < 3; ++i) { brush_mins[i] = 0; brush_maxs[i] = 64; }
	brush_mins[hidden] = 3.25f; brush_maxs[hidden] = 67.25f;
	brush_mins[horizontal] = 16; brush_maxs[horizontal] = 80;
	brush_mins[vertical] = 32; brush_maxs[vertical] = 96;
	int x, y; Pixel (48, 64, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); assert (selected == 0);
	Mouse (x + 32, y - 16); Click (K_MOUSE1, false);
	ExpectNear (brush_mins[horizontal], 48); ExpectNear (brush_maxs[horizontal], 112);
	ExpectNear (brush_mins[vertical], 48); ExpectNear (brush_maxs[vertical], 112);
	ExpectNear (brush_mins[hidden], 3.25f); ExpectNear (brush_maxs[hidden], 67.25f);
	Key (K_PGUP); ExpectNear (brush_mins[hidden], 19.25f); ExpectNear (brush_maxs[hidden], 83.25f);
	Click (K_SHIFT, true); Key (K_PGUP); Click (K_SHIFT, false);
	ExpectNear (brush_mins[hidden], 19.25f); ExpectNear (brush_maxs[hidden], 99.25f);
}
static void TestSectorResize (int key, int horizontal, int vertical, int hidden)
{
	InitOrtho (); View (key); count = 1; selected = 0; test_point_count = 0;
	for (int i = 0; i < 3; ++i) { brush_mins[i] = 0; brush_maxs[i] = 64; }
	brush_mins[hidden] = 3.25f; brush_maxs[hidden] = 67.25f;
	brush_mins[horizontal] = 16; brush_maxs[horizontal] = 80;
	brush_mins[vertical] = 32; brush_maxs[vertical] = 96;
	int x, y; Pixel (80, 32, &x, &y);
	Mouse (x - 2, y - 2); Click (K_MOUSE1, true); Mouse (x + 16, y + 16); Click (K_MOUSE1, false);
	ExpectNear (brush_mins[horizontal], 16); ExpectNear (brush_maxs[horizontal], 96);
	ExpectNear (brush_mins[vertical], 16); ExpectNear (brush_maxs[vertical], 96);
	ExpectNear (brush_mins[hidden], 3.25f); ExpectNear (brush_maxs[hidden], 67.25f);
}
static void TestCreate (int key, int horizontal, int vertical, int hidden, float focus)
{
	InitOrtho (); View (key); count = 0; selected = -1; test_point_count = 0; created_props = 0;
	Key ('g'); /* prop_static, created directly inside the world */
	int x0, y0, x1, y1; Pixel (32, 48, &x0, &y0); Pixel (64, 80, &x1, &y1);
	Click (K_SHIFT, true); Mouse (x0, y0); Click (K_MOUSE1, true);
	Mouse (x1, y1); Click (K_MOUSE1, false); Click (K_SHIFT, false);
	assert (created_props == 1 && created_prop_type == 1);
	ExpectNear (brush_mins[horizontal], 32); ExpectNear (brush_maxs[horizontal], 64);
	ExpectNear (brush_mins[vertical], 48); ExpectNear (brush_maxs[vertical], 80);
	ExpectNear (brush_maxs[hidden] - brush_mins[hidden], 128);
	assert (focus >= brush_mins[hidden] && focus <= brush_maxs[hidden]);
}
static void TestVertexDrag (int key, int horizontal, int vertical, int hidden)
{
	InitOrtho (); View (key); count = 1; selected = 0; test_point_count = 0; ortho_vertex_moves = 0;
	for (int i = 0; i < 3; ++i) { brush_mins[i] = -128; brush_maxs[i] = 128; ortho_vertex[i] = 0; }
	ortho_vertex[horizontal] = 16; ortho_vertex[vertical] = 48; ortho_vertex[hidden] = 3.25f;
	Key ('v'); int x, y; Pixel (16, 48, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (ortho_vertex_moves == 0); /* A click must not snap an off-grid depth. */
	Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 32, y - 16); Click (K_MOUSE1, false);
	assert (ortho_vertex_moves == 1); ExpectNear (ortho_vertex[horizontal], 48);
	ExpectNear (ortho_vertex[vertical], 64); ExpectNear (ortho_vertex[hidden], 3.25f);
}
static void TestVertexWeld (int key, int horizontal, int vertical, int hidden, qboolean same_depth, qboolean hidden_alias)
{
	InitOrtho (); View (key); count = 2; selected = 0; test_point_count = 0; ortho_vertex_moves = ortho_vertex_merges = 0; ortho_snap = true;
	for (int i = 0; i < 3; ++i) { brush_mins[i] = -128; brush_maxs[i] = 128; ortho_vertex[i] = ortho_target[i] = 0; }
	ortho_vertex[horizontal] = 16; ortho_vertex[vertical] = 48; ortho_vertex[hidden] = 3.25f;
	ortho_target[horizontal] = 48; ortho_target[vertical] = 64; ortho_target[hidden] = same_depth ? 3.25f : 19.25f; ortho_hidden_alias = hidden_alias;
	Key ('v'); int x, y; Pixel (16, 48, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 32, y - 16); Click (K_MOUSE1, false);
	if (same_depth && !hidden_alias) assert (ortho_vertex_merges == 1 && ortho_vertex_moves == 0);
	else { assert (ortho_vertex_merges == 0 && ortho_vertex_moves == 1); ExpectNear (ortho_vertex[hidden], 3.25f); }
}
static void TestLightCreate (int key, int horizontal, int vertical, int hidden, float focus)
{
	InitOrtho (); View (key); count = 0; selected = -1; test_point_count = 0;
	int x, y; Pixel (32, 64, &x, &y); Mouse (x, y); Key ('h');
	assert (test_point_count == 1 && test_point_selected == 0);
	ExpectNear (test_points[0][horizontal], 32); ExpectNear (test_points[0][vertical], 64);
	/* Hidden coordinate is snapped near the focused plane. */
	assert (fabsf (test_points[0][hidden] - focus) <= 8.01f);
}
static float InfoGrid (void)
{
	char info[256]; float grid = 0; EditorUI_GetInfo (info, sizeof (info));
	const char *at = strstr (info, "GRID "); assert (at && sscanf (at + 5, "%f", &grid) == 1);
	return grid;
}
/* [ and ] halve and double the grid that positions snap to. */
static void TestGrid (void)
{
	InitOrtho (); View ('1'); count = 1; selected = -1; test_point_count = 0;
	for (int i = 0; i < 3; ++i) { brush_mins[i] = 0; brush_maxs[i] = 64; }
	const editor_action_t *smaller = EditorActions_Find ("view.grid_smaller"), *larger = EditorActions_Find ("view.grid_larger");
	assert (InfoGrid () == 16 && EditorActions_Enabled (smaller) && EditorActions_Enabled (larger));
	/* Lines every 16 units, a stronger one every 64, at one pixel a unit.
	 * The line through the origin is drawn apart and not counted. */
	float scene[4]; EditorUI_GetViewport (scene); const int across = (int)scene[2];
	grid_lines = grid_strong_lines = 0; EditorUI_Draw (NULL);
	int fine = grid_lines, strong = grid_strong_lines;
	assert (abs (fine + strong - (across / 16 - 1)) <= 1 && abs (strong - (across / 64 - 1)) <= 1 && strong >= 3);
	Key (K_PGDN); /* a nudge is not a grid change */
	assert (InfoGrid () == 16);
	Key ('['); assert (InfoGrid () == 8 && !strcmp (EditorUI_GetStatus (), "Grid 8"));
	/* An 8-unit grid would be too dense to draw at this zoom; every other line is shown. */
	grid_lines = grid_strong_lines = 0; EditorUI_Draw (NULL); assert (grid_lines == fine && grid_strong_lines == strong);
	/* Moving a volume snaps to the new grid, and so do the other drags. */
	int x, y; Pixel (32, 32, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); assert (selected == 0); Mouse (x + 9, y - 23); Click (K_MOUSE1, false);
	ExpectNear (brush_mins[0], 8); ExpectNear (brush_mins[1], 24); ExpectNear (brush_maxs[0], 72);
	Key (K_PGUP); ExpectNear (brush_mins[2], 8); ExpectNear (brush_maxs[2], 72);
	Click (K_SHIFT, true); Key (K_PGDN); ExpectNear (brush_mins[2], 8); ExpectNear (brush_maxs[2], 64);
	/* A volume cannot be made thinner than one grid step. */
	for (int i = 0; i < 10; ++i) Key (K_PGDN);
	Click (K_SHIFT, false); ExpectNear (brush_mins[2], 8); ExpectNear (brush_maxs[2], 16);
	for (int i = 0; i < 3; ++i) { brush_mins[i] = 0; brush_maxs[i] = 64; }
	Key (K_DEL); count = 0; selected = -1;
	int x0, y0, x1, y1; Pixel (-23, 9, &x0, &y0); Pixel (33, 71, &x1, &y1);
	Click (K_SHIFT, true); Mouse (x0, y0); Click (K_MOUSE1, true); Mouse (x1, y1); Click (K_MOUSE1, false); Click (K_SHIFT, false);
	ExpectNear (brush_mins[0], -24); ExpectNear (brush_mins[1], 8); ExpectNear (brush_maxs[0], 32); ExpectNear (brush_maxs[1], 72);
	test_point_count = 0; Pixel (101, 43, &x, &y); Mouse (x, y); Key ('h');
	assert (test_point_count == 1); ExpectNear (test_points[0][0], 104); ExpectNear (test_points[0][1], 40);
	/* Down to one unit and no further. */
	Key ('['); Key ('['); Key ('['); assert (InfoGrid () == 1 && !EditorActions_Enabled (smaller) && EditorActions_Enabled (larger));
	EditorUI_KeyEvent ('[', true); EditorUI_KeyEvent ('[', false); assert (InfoGrid () == 1);
	/* Up to 256 and no further. */
	for (int i = 0; i < 8; ++i) Key (']');
	assert (InfoGrid () == 256 && EditorActions_Enabled (smaller) && !EditorActions_Enabled (larger) && !strcmp (EditorUI_GetStatus (), "Grid 256"));
	EditorUI_KeyEvent (']', true); EditorUI_KeyEvent (']', false); assert (InfoGrid () == 256);
	/* A grid of 64 or more has no stronger lines; at 256 the scene is narrower than two steps. */
	grid_lines = grid_strong_lines = 0; EditorUI_Draw (NULL); assert (grid_lines <= across / 256 && !grid_strong_lines);
	Key ('['); Key ('['); assert (InfoGrid () == 64);
	grid_lines = grid_strong_lines = 0; EditorUI_Draw (NULL); assert (grid_lines == strong && !grid_strong_lines);
	/* The grid does not change in the middle of a drag, and it stays through
	 * a change of view or document. Ctrl and Shift with the keys are not grid commands. */
	count = 1; selected = -1; for (int i = 0; i < 3; ++i) { brush_mins[i] = 0; brush_maxs[i] = 64; }
	Pixel (32, 32, &x, &y); Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 70, y); Key ('['); assert (InfoGrid () == 64);
	Click (K_MOUSE1, false); ExpectNear (brush_mins[0], 64);
	Click (K_CTRL, true); EditorUI_KeyEvent ('[', true); EditorUI_KeyEvent ('[', false); Click (K_CTRL, false); assert (InfoGrid () == 64);
	View ('2'); assert (InfoGrid () == 64); View ('4');
	assert (InfoGrid () == 64); /* shown in the 3D view too */
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); View ('1'); assert (InfoGrid () == 64);
	Key ('['); Key ('['); assert (InfoGrid () == 16);
}
static void TestPanZoomOddResolution (void)
{
	glwidth = 641; glheight = 481; InitOrtho (); View ('2');
	Mouse (431, 177); float h, v, x, y, after_h, after_v;
	EditorUI_ScreenToWorld (431, 177, &h, &v); Key (K_MWHEELUP);
	EditorUI_ScreenToWorld (431, 177, &after_h, &after_v); ExpectNear (after_h, h); ExpectNear (after_v, v);
	Click (K_MOUSE2, true); Mouse (462, 194); Click (K_MOUSE2, false);
	EditorUI_WorldToScreen (h, v, &x, &y); ExpectNear (x, 462); ExpectNear (y, 194);
	glwidth = 640; glheight = 480;
}
static void TestFarCoordinates (void)
{
	InitOrtho (); const vec3_t far_origin = {1000000, -1000000, 1000000}; EditorUI_Focus (far_origin); View ('2');
	test_point_count = 1; test_point_selected = -1;
	test_points[0][0] = 1000016; test_points[0][1] = -999999.75f; test_points[0][2] = 1000048;
	int x, y; Pixel (test_points[0][0], test_points[0][2], &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 32, y - 16); Click (K_MOUSE1, false);
	assert (test_point_moves == 1); ExpectNear (test_points[0][0], 1000048); ExpectNear (test_points[0][1], -999999.75f);
	ExpectNear (test_points[0][2], 1000064);
}
static void TestVisibleSourceEdges (void)
{
	InitOrtho (); View ('3'); count = 1; selected = 0; outline_fixture = 1; outline_lines = outline_fills = 0;
	EditorUI_Draw (NULL);
	/* The two render triangles project into a right-view quad, with only its
	 * four real boundaries drawn and no artificial diagonal. */
	assert (outline_lines == 4 && outline_fills == 0);
	outline_fixture = 0;
}
static void TestToolbar (void)
{
	glwidth = 1280; glheight = 720; InitOrtho (); View ('4');
	Mouse (1163, 12); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorUI_GetView () == EDITOR_VIEW_FRONT);
	Mouse (1237, 12); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorUI_GetView () == EDITOR_VIEW_RIGHT);
	Mouse (1089, 12); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorUI_GetView () == EDITOR_VIEW_TOP);
	/* A focused toolbar button must not consume the editor Delete shortcut. */
	count = 1; selected = 0; Key (K_DEL); assert (count == 0 && selected == -1);
	/* A press on the toolbar followed by release over the canvas must not
	 * start a scene drag or activate a button released outside its bounds. */
	count = 0; selected = -1;
	Mouse (1237, 12); Click (K_MOUSE1, true); Mouse (640, 368); Click (K_MOUSE1, false);
	assert (EditorUI_GetView () == EDITOR_VIEW_TOP && count == 0);
	/* Right and middle button captures over the bar must not pan the view or
	 * leave a stuck pan when released over the canvas. */
	for (int button = K_MOUSE2; button <= K_MOUSE3; ++button)
	{
		float h0, v0, h1, v1;
		EditorUI_ScreenToWorld (640, 368, &h0, &v0);
		Mouse (1237, 12); Click (button, true); Mouse (640, 368); Click (button, false);
		EditorUI_ScreenToWorld (640, 368, &h1, &v1); ExpectNear (h1, h0); ExpectNear (v1, v0);
		Mouse (640, 368); Click (K_MOUSE2, true); Mouse (656, 368); Click (K_MOUSE2, false);
		EditorUI_ScreenToWorld (640, 368, &h1, &v1); ExpectNear (h1, h0 - 16); ExpectNear (v1, v0);
	}
	Key ('2'); assert (EditorUI_GetView () == EDITOR_VIEW_FRONT);
	Key (K_TAB); assert (EditorUI_GetView () == EDITOR_VIEW_RIGHT);
	/* The button of the active view is drawn checked, and only that one. */
	cb_context_t *drawing = (cb_context_t *)(uintptr_t)1;
	Mouse (640, 368);
	checked_button_fills = 0; EditorControls_Draw (drawing); assert (checked_button_fills == 1);
	float right_x = checked_button_x;
	Key ('1'); checked_button_fills = 0; EditorControls_Draw (drawing);
	assert (checked_button_fills == 1 && checked_button_x < right_x);
	/* Resting on a view button shows its action's label and shortcut. */
	const double before = realtime; realtime = 50;
	*ui_tooltip_text = 0; Mouse (1163, 12); EditorControls_Draw (drawing); assert (!*ui_tooltip_text);
	realtime += 0.6; EditorUI_Update (); EditorControls_Draw (drawing); assert (!strcmp (ui_tooltip_text, "Front View (2)"));
	*ui_tooltip_text = 0; Mouse (1237, 12); EditorControls_Draw (drawing); assert (!*ui_tooltip_text);
	realtime += 0.6; EditorUI_Update (); EditorControls_Draw (drawing); assert (!strcmp (ui_tooltip_text, "Right View (3)"));
	realtime = before;
	EditorUI_SetActive (false); glwidth = 640; glheight = 480;
}
/* The interface is authored in units that EditorUI_Scale turns into pixels:
 * controls, pointer positions, the header and footer bands and text size. */
static void TestScaledInterface (void)
{
	float h0, v0, h1, v1;
	glwidth = 1280; glheight = 720; EditorUI_SetScale (0); InitOrtho (); View ('1');
	assert (EditorUI_Scale () == 1);
	EditorUI_ScreenToWorld (640, 368, &h0, &v0); /* centre of the 48..688 viewport band */
	EditorUI_SetActive (false);

	glwidth = 2560; glheight = 1440; EditorUI_SetScale (2); InitOrtho (); View ('1');
	assert (EditorUI_Scale () == 2);
	EditorUI_ScreenToWorld (1280, 736, &h1, &v1); /* band is now 96..1376 */
	ExpectNear (h1, h0); ExpectNear (v1, v0);
	ui_text_draws = 0; EditorControls_Draw ((cb_context_t *)(uintptr_t)1);
	assert (ui_text_draws && ui_text_last_size == 22);
	/* The toolbar sits at twice its unscaled pixel position. */
	Mouse (2 * 1163, 2 * 12); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorUI_GetView () == EDITOR_VIEW_FRONT);
	/* Its unscaled position is now empty header, not a button. */
	Mouse (1163, 12); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorUI_GetView () == EDITOR_VIEW_FRONT);
	Mouse (2 * 1089, 2 * 12); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorUI_GetView () == EDITOR_VIEW_TOP);
	EditorUI_SetActive (false);

	/* Automatic scale: quarter steps from the window height, never below 1. */
	EditorUI_SetScale (0);
	glheight = 1440; assert (EditorUI_Scale () == 1.5f);
	glheight = 1080; assert (EditorUI_Scale () == 1.25f);
	glheight = 2160; assert (EditorUI_Scale () == 2.5f);
	glheight = 480; assert (EditorUI_Scale () == 1);
	EditorUI_SetScale (-3); assert (EditorUI_Scale () == 1);
	EditorUI_SetScale (100); assert (EditorUI_Scale () == 8);
	EditorUI_SetScale (0); glwidth = 640; glheight = 480;
}
static void TrackSceneReset (void)
{
	track_scene = true; scene_fills = scene_polys = 0;
	for (int i = 0; i < 2; ++i) { scene_fill_min[i] = scene_poly_min[i] = 1e30f; scene_fill_max[i] = scene_poly_max[i] = -1e30f; }
}
/* The scene viewport is a rectangle anywhere in the window: its centre is the
 * projection centre, the scene is clipped to it, and input outside it is not
 * scene input. The shell places it between its bars and panels, so this
 * test moves it by giving the shell different sizes. */
static void TestViewportRectangle (void)
{
	/* A 60-unit menu bar, 120-unit status bar, 100-unit tool strip and a
	 * docked 140-unit inspector leave x 100..500, y 60..360: centre (300, 210). */
	static const editor_chrome_t offset = {60, 120, 100, 140, 0};
	const float rect[4] = {100, 60, 400, 300};
	float got[4], h0, v0, h1, v1;
	glwidth = 640; glheight = 480; EditorUI_SetScale (0);

	/* Orthographic: same world point under the centre of either viewport. */
	InitOrtho (); View ('1'); count = 0; selected = -1; test_point_count = 0;
	EditorUI_GetViewport (got); assert (got[0] == 0 && got[1] == 48 && got[2] == 640 && got[3] == 400);
	EditorUI_ScreenToWorld (320, 248, &h0, &v0);
	EditorControls_SetChrome (&offset); EditorUI_Update ();
	EditorUI_GetViewport (got); assert (!memcmp (got, rect, sizeof (got)));
	EditorUI_ScreenToWorld (300, 210, &h1, &v1); ExpectNear (h1, h0); ExpectNear (v1, v0);
	float sx, sy; EditorUI_WorldToScreen (h0 + 10, v0 + 10, &sx, &sy); ExpectNear (sx, 310); ExpectNear (sy, 200);
	/* The background and grid cover the rectangle and nothing beyond it. */
	TrackSceneReset (); EditorUI_Draw (NULL); track_scene = false;
	assert (scene_fills > 4);
	ExpectNear (scene_fill_min[0], 100); ExpectNear (scene_fill_max[0], 500);
	ExpectNear (scene_fill_min[1], 60); ExpectNear (scene_fill_max[1], 360);
	/* A drag that starts outside the rectangle, here on the tool strip,
	 * creates nothing; one inside it does. */
	Click (K_SHIFT, true); Mouse (40, 200); Click (K_MOUSE1, true); Mouse (90, 250); Click (K_MOUSE1, false);
	assert (count == 0);
	int x0, y0, x1, y1; Pixel (32, 48, &x0, &y0); Pixel (64, 80, &x1, &y1);
	assert (x0 > 100 && x1 < 500 && y1 > 60 && y0 < 360);
	Mouse (x0, y0); Click (K_MOUSE1, true); Mouse (x1, y1); Click (K_MOUSE1, false); Click (K_SHIFT, false);
	assert (count == 1);
	ExpectNear (brush_mins[0], 32); ExpectNear (brush_maxs[0], 64); ExpectNear (brush_mins[1], 48); ExpectNear (brush_maxs[1], 80);
	/* Neither the wheel nor a pan drag over the inspector moves the view. */
	Mouse (560, 200); Key (K_MWHEELUP); Click (K_MOUSE2, true); Mouse (600, 240); Click (K_MOUSE2, false);
	EditorUI_ScreenToWorld (300, 210, &h1, &v1); ExpectNear (h1, h0); ExpectNear (v1, v0);
	/* Inside, the wheel zooms about the pointer. */
	Mouse (300, 210); Key (K_MWHEELUP);
	EditorUI_WorldToScreen (h0 + 10, v0 + 10, &sx, &sy); ExpectNear (sx, 312.5f); ExpectNear (sy, 197.5f);
	EditorUI_SetActive (false);

	/* Perspective: a quad 128 units ahead spans +-64 units, which is +-97.5
	 * pixels about the centre at this viewport's focal length (300 * 0.65). */
	const vec3_t origin = {0, 0, 32};
	InitOrtho (); EditorUI_Focus (origin); View ('4'); count = 1; selected = -1; test_point_count = 0;
	sector_document = true; outline_fixture = 1;
	Mouse (1, 1); /* off the scene, so that nothing is outlined as hovered */
	TrackSceneReset (); EditorUI_Draw (NULL); track_scene = false;
	assert (scene_polys >= 2);
	ExpectNear (scene_poly_min[0], 202.5f); ExpectNear (scene_poly_max[0], 397.5f);
	ExpectNear (scene_poly_min[1], 112.5f); ExpectNear (scene_poly_max[1], 307.5f);
	/* Between the usual bands the same quad projects about (320, 248) at 260. */
	EditorControls_SetChrome (&legacy_chrome); EditorUI_Update ();
	TrackSceneReset (); EditorUI_Draw (NULL); track_scene = false;
	ExpectNear (scene_poly_min[0], 190); ExpectNear (scene_poly_max[0], 450);
	ExpectNear (scene_poly_min[1], 118); ExpectNear (scene_poly_max[1], 378);
	outline_fixture = 0; sector_document = false;
	/* A triangle reaching past the right edge is clipped at the rectangle,
	 * not at the window. */
	EditorControls_SetChrome (&offset); EditorUI_Update (); clipping_face = true;
	TrackSceneReset (); EditorUI_Draw (NULL); track_scene = false;
	assert (scene_polys >= 1 && scene_poly_min[0] >= 100 && scene_poly_min[1] >= 60 && scene_poly_max[1] <= 360);
	ExpectNear (scene_poly_max[0], 500);
	clipping_face = false;
	/* Picking: the centre of the rectangle looks along the view axis. */
	outline_fixture = 1; sector_document = true; selected = -1;
	Mouse (300, 210); Click (K_MOUSE1, true); Click (K_MOUSE1, false); assert (selected == 0);
	selected = -1; Mouse (560, 210); Click (K_MOUSE1, true); Click (K_MOUSE1, false); assert (selected == -1);
	/* Just inside the quad's projected edge hits it; just outside misses. */
	selected = -1; Mouse (395, 210); Click (K_MOUSE1, true); Click (K_MOUSE1, false); assert (selected == 0);
	selected = -1; Mouse (400, 210); Click (K_MOUSE1, true); Click (K_MOUSE1, false); assert (selected == -1);
	outline_fixture = 0; sector_document = false; count = 0; selected = -1;

	/* A rectangle set directly is clamped to the window and rounded down to
	 * pixels; a nonfinite one, like none, means the whole window. */
	const float oversize[4] = {-50.5f, 400.9f, 2000, 2000}, bad[4] = {0, 0, NAN, 10};
	EditorUI_SetViewport (oversize); EditorUI_GetViewport (got);
	assert (got[0] == 0 && got[1] == 400 && got[2] == 640 && got[3] == 80);
	EditorUI_SetViewport (bad); EditorUI_GetViewport (got);
	assert (got[0] == 0 && got[1] == 0 && got[2] == 640 && got[3] == 480);
	EditorUI_SetViewport (NULL); EditorUI_GetViewport (got);
	assert (got[0] == 0 && got[1] == 0 && got[2] == 640 && got[3] == 480);
	EditorControls_SetChrome (&legacy_chrome); EditorUI_SetActive (false);
}
/* Keyboard commands are entries in the action registry. This pins the
 * default shortcut of every action and checks that each key still has the
 * effect it had when the keys were compared by hand in the view code. */
static const editor_action_t *Act (const char *id)
{
	const editor_action_t *action = EditorActions_Find (id); assert (action); return action;
}
static void TestActionRegistry (void)
{
	static const struct { const char *id, *first, *second; } expected[] = {
		{"file.new", "Ctrl+N", ""}, {"file.open", "Ctrl+O", ""}, {"file.save", "Ctrl+S", ""}, {"file.save_as", "Ctrl+Shift+S", ""},
		{"recent.1", "", ""}, {"recent.2", "", ""}, {"recent.3", "", ""}, {"recent.4", "", ""}, {"edit.undo", "Ctrl+Z", ""}, {"edit.redo", "Ctrl+Y", "Ctrl+Shift+Z"},
		{"edit.duplicate", "Ctrl+D", ""}, {"edit.delete", "Del", ""}, {"edit.select_all", "Ctrl+A", ""}, {"edit.select_none", "Ctrl+Shift+A", ""}, {"edit.merge", "Ctrl+M", ""},
		{"edit.reference", "", ""},
		{"edit.nudge_forward", "PgUp", ""}, {"edit.nudge_back", "PgDn", ""}, {"edit.extend", "Shift+PgUp", ""}, {"edit.shorten", "Shift+PgDn", ""},
		{"view.perspective", "4", ""}, {"view.top", "1", ""}, {"view.front", "2", ""}, {"view.right", "3", ""},
		{"view.next", "Tab", ""}, {"view.grid_smaller", "[", ""}, {"view.grid_larger", "]", ""}, {"view.materials", "", ""}, {"view.inspector", "I", ""}, {"view.screenshot", "F12", ""},
		{"tool.select", "", ""}, {"tool.box", "B", ""}, {"tool.face", "F", ""}, {"tool.vertex", "V", ""}, {"tool.merge_vertices", "Shift+M", ""},
		{"tool.edge", "J", ""}, {"edge.sharp", "Shift+J", ""}, {"tool.knife", "K", ""},
		{"face.link", "L", ""}, {"face.unlink", "U", ""}, {"face.material", "T", ""}, {"face.pick_material", "Shift+T", ""},
		{"face.align", "Ctrl+T", ""}, {"face.fit", "Ctrl+Shift+T", ""}, {"face.extrude", "X", ""}, {"face.recess", "Shift+X", ""}, {"material.browse", "M", ""}, {"sector.cycle_type", "O", ""},
		{"create.type", "G", ""}, {"create.light", "H", ""}, {"create.spawn", "P", ""}, {"create.node", "N", ""},
		{"map.play", "Ctrl+P", "F9"},
		{"help.palette", "Ctrl+Shift+P", ""}, {"help.shortcuts", "F1", ""}};
	glwidth = 640; glheight = 480; EditorActions_Clear (); InitOrtho (); View ('1');
	assert (EditorActions_Count () == countof (expected));
	for (size_t i = 0; i < countof (expected); ++i)
	{
		const editor_action_t *action = EditorActions_Get (i); char text[32];
		/* Only the recent-map slots may have an empty label, while unused. */
		assert (!strcmp (action->id, expected[i].id) && action->label && action->menu && *action->menu);
		assert (*action->label || !strncmp (action->id, "recent.", 7));
		EditorUI_FormatShortcut (action, 0, text, sizeof (text)); assert (!strcmp (text, expected[i].first));
		EditorUI_FormatShortcut (action, 1, text, sizeof (text)); assert (!strcmp (text, expected[i].second));
	}
	/* Setting the adapter again re-registers in place rather than duplicating. */
	InitOrtho (); View ('1'); assert (EditorActions_Count () == countof (expected));
	EditorUI_Draw (NULL); assert (!strstr (footer_status, "could not be registered"));

	/* Session actions reach the adapter; Ctrl is required and Shift picks redo. */
	static const struct { int key; qboolean shift; editor_ui_action_t action; } session[] = {
		{'s', false, EDITOR_UI_SAVE}, {'z', false, EDITOR_UI_UNDO}, {'y', false, EDITOR_UI_REDO},
		{'z', true, EDITOR_UI_REDO}, {'p', false, EDITOR_UI_PLAY}, {'y', true, EDITOR_UI_REDO}};
	for (size_t i = 0; i < countof (session); ++i)
	{
		actions = 0; Click (K_CTRL, true); if (session[i].shift) Click (K_SHIFT, true);
		Key (session[i].key);
		if (session[i].shift) Click (K_SHIFT, false);
		Click (K_CTRL, false); assert (actions == 1 << session[i].action);
	}
	/* The same letters without Ctrl are other commands or nothing. */
	actions = 0; Key (K_F12); assert (actions == 1 << EDITOR_UI_SCREENSHOT); /* the game's usual screenshot key */
	actions = 0; spawns = 0; Key ('s'); Key ('z'); Key ('y'); assert (!actions);
	Mouse (320, 248); Key ('p'); assert (!actions && spawns == 1);

	/* Views, by key and by running the action directly. */
	Key ('2'); assert (EditorUI_GetView () == EDITOR_VIEW_FRONT && EditorActions_Checked (Act ("view.front")) && !EditorActions_Checked (Act ("view.top")));
	Key ('3'); assert (EditorUI_GetView () == EDITOR_VIEW_RIGHT);
	Key ('4'); assert (EditorUI_GetView () == EDITOR_VIEW_PERSPECTIVE);
	Key (K_TAB); assert (EditorUI_GetView () == EDITOR_VIEW_TOP);
	Click (K_SHIFT, true); Key (K_TAB); Click (K_SHIFT, false); assert (EditorUI_GetView () == EDITOR_VIEW_FRONT); /* Shift does not block */
	Click (K_CTRL, true); Key ('1'); Click (K_CTRL, false); assert (EditorUI_GetView () == EDITOR_VIEW_FRONT); /* Ctrl does */
	assert (EditorActions_Run (Act ("view.top")) && EditorUI_GetView () == EDITOR_VIEW_TOP);

	/* The inspector toggle. */
	qboolean open = EditorControls_InspectorOpen ();
	Key ('i'); assert (EditorControls_InspectorOpen () == !open && EditorActions_Checked (Act ("view.inspector")) == !open);
	Key ('i'); assert (EditorControls_InspectorOpen () == open);

	/* Tools: orthographic views offer the vertex tool only. A bound key is
	 * consumed while its action is unavailable, and does nothing. */
	assert (EditorActions_Enabled (Act ("tool.vertex")) && !EditorActions_Enabled (Act ("tool.face")) && !EditorActions_Enabled (Act ("tool.knife")));
	Key ('v'); assert (EditorActions_Checked (Act ("tool.vertex")));
	Key ('f'); assert (EditorActions_Checked (Act ("tool.vertex")) && !EditorActions_Checked (Act ("tool.face")));
	Key ('k'); assert (EditorActions_Checked (Act ("tool.vertex")) && !EditorActions_Checked (Act ("tool.knife")));
	Key ('v'); assert (!EditorActions_Checked (Act ("tool.vertex")));
	Key ('4');
	assert (EditorActions_Enabled (Act ("tool.face")) && EditorActions_Enabled (Act ("tool.knife")));
	Key ('f'); assert (EditorActions_Checked (Act ("tool.face")));
	Key ('k'); assert (EditorActions_Checked (Act ("tool.knife")) && !EditorActions_Checked (Act ("tool.face")));
	Key ('k'); assert (!EditorActions_Checked (Act ("tool.knife")));
	assert (!EditorActions_Enabled (Act ("face.link")) && !EditorActions_Run (Act ("face.link"))); /* no face selected */
	Key ('1');
	sector_document = false; /* a legacy brush document has no sector tools */
	assert (!EditorActions_Enabled (Act ("tool.vertex")) && !EditorActions_Enabled (Act ("create.type")) && !EditorActions_Enabled (Act ("sector.cycle_type")));
	assert (EditorUI_KeyEvent ('v', true) && EditorUI_KeyEvent ('v', false));
	assert (EditorUI_KeyEvent ('g', true) && EditorUI_KeyEvent ('g', false));
	sector_document = true;
	/* Neither key changed anything underneath while it was unavailable. */
	assert (!EditorActions_Checked (Act ("tool.vertex")));

	/* Creation. */
	Key ('g'); EditorUI_Draw (NULL); assert (!strcmp (footer_status, "Create: prop_static"));
	Key ('g'); Key ('g'); Key ('g'); EditorUI_Draw (NULL); assert (!strcmp (footer_status, "Create: world"));
	Mouse (320, 248); Key ('h'); assert (test_point_count == 1);
	Click (K_SHIFT, true); Key ('h'); Click (K_SHIFT, false); assert (test_point_count == 2);
	Click (K_CTRL, true); Key ('h'); Click (K_CTRL, false); assert (test_point_count == 2);
	/* With the pointer off the scene, as when the command comes from a menu,
	 * the light goes to the middle of the view. */
	float centre_h, centre_v; EditorUI_ScreenToWorld (320, 248, &centre_h, &centre_v);
	Mouse (320, 10); Key ('h'); assert (test_point_count == 3);
	ExpectNear (test_points[2][0], floorf (centre_h / 16 + 0.5f) * 16); ExpectNear (test_points[2][1], floorf (centre_v / 16 + 0.5f) * 16);
	spawns = 0; Key ('p'); assert (spawns == 1);
	ExpectNear (spawn[0], floorf (centre_h / 16 + 0.5f) * 16); ExpectNear (spawn[1], floorf (centre_v / 16 + 0.5f) * 16);
	Mouse (320, 248);
	/* The Select tool returns from any tool to whole-sector editing. */
	Key ('v'); assert (EditorActions_Checked (Act ("tool.vertex")) && !EditorActions_Checked (Act ("tool.select")));
	assert (EditorActions_Run (Act ("tool.select")) && EditorActions_Checked (Act ("tool.select")) && !EditorActions_Checked (Act ("tool.vertex")));

	/* Selection commands act on the selected point first, then the volume. */
	count = 1; selected = 0; test_point_selected = -1; test_prop_type = 0;
	for (int i = 0; i < 3; ++i) { brush_mins[i] = 0; brush_maxs[i] = 64; }
	Key ('o'); assert (test_prop_type == 1);
	Key (K_PGUP); assert (brush_mins[2] == 16 && brush_maxs[2] == 80 && brush_mins[0] == 0); /* top view looks down Z */
	Key (K_PGDN); assert (brush_mins[2] == 0 && brush_maxs[2] == 64);
	Click (K_SHIFT, true); Key (K_PGUP); assert (brush_mins[2] == 0 && brush_maxs[2] == 80);
	Key (K_PGDN); Key (K_PGDN); Key (K_PGDN); Key (K_PGDN); Key (K_PGDN); Click (K_SHIFT, false);
	assert (brush_mins[2] == 0 && brush_maxs[2] == 16); /* never thinner than one grid step */
	Click (K_CTRL, true); Key (K_PGUP); Click (K_CTRL, false); assert (brush_maxs[2] == 16);
	Key ('2'); Key (K_PGUP); assert (brush_mins[1] == 16 && brush_maxs[1] == 80); Key ('1'); /* front view looks down Y */
	int duplicates = test_point_duplicates;
	Click (K_CTRL, true); Key ('d'); Click (K_CTRL, false); assert (test_point_duplicates == duplicates + 1);
	Key ('d'); assert (test_point_duplicates == duplicates + 1);
	test_point_selected = 0; selected = -1; test_point_moves = 0; float depth = test_points[0][2];
	Key (K_PGUP); assert (test_point_moves == 1 && test_points[0][2] == depth + 16);
	Click (K_SHIFT, true); Key (K_PGDN); Click (K_SHIFT, false); assert (test_point_moves == 2 && test_points[0][2] == depth);
	int removals = test_point_removals; Key (K_DEL); assert (test_point_removals == removals + 1 && count == 1);
	selected = 0; Key (K_DEL); assert (count == 0 && selected == -1);
	EditorUI_SetActive (false);
}
/* The shell at its default sizes: a 24-unit menu bar, 68-unit tool strip,
 * 22-unit status bar and a docked 240-unit inspector. The stub font is 6
 * pixels a glyph and 12 high; menus and their items have 4 units of padding. */
static qboolean Shown (const char *text)
{
	for (int i = 0; i < ui_text_seen; ++i) if (!strcmp (ui_texts[i], text)) return true;
	return false;
}
static void DrawShell (void)
{
	ui_text_seen = 0; EditorControls_Draw ((cb_context_t *)(uintptr_t)1);
}
static void Press (int x, int y)
{
	Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
}
static void TestShell (void)
{
	float got[4];
	EditorControls_SetChrome (NULL); glwidth = 1280; glheight = 720; EditorUI_SetScale (0);
	InitOrtho (); View ('1'); count = 1; selected = -1; test_point_count = 0; actions = 0;
	for (int i = 0; i < 3; ++i) { brush_mins[i] = 0; brush_maxs[i] = 64; }

	/* The scene has what the bars and panels leave (menus 24 and the toolbar
	 * 30 above, the Hierarchy 220 at the left, the Inspector 300 at the
	 * right, the status bar 22 below), and follows the inspector. */
	EditorUI_GetViewport (got); assert (got[0] == 220 && got[1] == 54 && got[2] == 760 && got[3] == 644);
	Key ('i'); EditorUI_Update (); EditorUI_GetViewport (got); assert (got[0] == 220 && got[2] == 1060);
	Key ('i'); EditorUI_Update (); EditorUI_GetViewport (got); assert (got[2] == 760);
	/* Docked, the inspector stays while nothing is selected, so the scene keeps its size. */
	DrawShell (); assert (Shown ("PROPERTIES") && Shown ("Nothing selected"));
	assert (Shown ("Hierarchy") && Shown ("Inspector") && Shown ("Map Properties") && Shown ("   Play"));
	assert (Shown ("File") && Shown ("Edit") && Shown ("View") && Shown ("Tools") && Shown ("Create") && Shown ("Map"));
	assert (Shown ("Select") && Shown ("Box") && Shown ("Face") && Shown ("Vertex") && Shown ("Knife") && Shown ("TOP"));
	assert (!Shown ("Save") && !Shown ("Undo")); /* menus are shut */

	/* The status bar shows the editor's message and its info line. */
	EditorUI_SetStatus ("Hello from the status bar"); EditorUI_Update ();
	char info[256]; EditorUI_GetInfo (info, sizeof (info));
	assert (strstr (info, "GRID 16") && strstr (info, "SECTORS 1"));
	DrawShell (); assert (Shown ("Hello from the status bar") && Shown (info));

	/* File > Save. An open menu takes the keyboard from the scene. */
	Press (20, 12); assert (EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Save") && Shown ("Ctrl+S") && !Shown ("Undo"));
	Key ('2'); assert (EditorUI_GetView () == EDITOR_VIEW_TOP);
	DrawShell (); assert (Shown ("New") && Shown ("Open...") && Shown ("Save As...") && Shown ("Ctrl+Shift+S"));
	Press (20, 38); assert (!actions && EditorControls_BlocksEditor ()); /* New: this adapter has no documents */
	Press (20, 78); assert (actions == 1 << EDITOR_UI_SAVE && !EditorControls_BlocksEditor ());
	/* Moving along the bar switches menus: Edit > Undo, then Redo below it. */
	actions = 0; Press (20, 12); Mouse (60, 12);
	DrawShell (); assert (Shown ("Undo") && Shown ("Ctrl+Z") && Shown ("Redo") && !Shown ("Save"));
	Press (60, 38); assert (actions == 1 << EDITOR_UI_UNDO && !EditorControls_BlocksEditor ());
	actions = 0; Press (60, 12); Press (60, 58); assert (actions == 1 << EDITOR_UI_REDO);
	/* A screenshot can be taken with a menu open; no other shortcut gets through. */
	actions = 0; Press (20, 12); Key (K_F12); assert (actions == 1 << EDITOR_UI_SCREENSHOT && EditorControls_BlocksEditor ());
	Click (K_CTRL, true); Key ('z'); Click (K_CTRL, false); assert (actions == 1 << EDITOR_UI_SCREENSHOT);
	assert (EditorControls_Cancel ()); EditorControls_EscapeReleased ();
	/* Escape closes a menu without running anything. */
	actions = 0; Press (20, 12); assert (EditorControls_Cancel ()); EditorControls_EscapeReleased ();
	assert (!EditorControls_BlocksEditor () && !actions);
	/* So does a press on the scene, and that press does not reach the scene. */
	Press (20, 12); selected = -1; Press (500, 400); assert (!EditorControls_BlocksEditor () && selected == -1);

	/* Tools: unavailable items are greyed and inert; the rest run their action. */
	Press (140, 12); assert (EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Select Tool") && Shown ("Knife Tool") && Shown ("K") && Shown ("Link Portal") && Shown ("Cycle Sector Type"));
	portal_links = 0; Press (140, 143); assert (EditorControls_BlocksEditor () && !portal_links); /* Link Portal: no face selected */
	Press (140, 78); assert (EditorControls_BlocksEditor () && !EditorActions_Checked (Act ("tool.face"))); /* Face Tool: not in a 2D view */
	Press (140, 98); assert (!EditorControls_BlocksEditor () && EditorActions_Checked (Act ("tool.vertex")));
	Press (140, 12); Press (140, 38); assert (EditorActions_Checked (Act ("tool.select")));
	/* Create > Light puts it in the middle of the view, since the pointer is on the menu. */
	Press (190, 12); Press (190, 58); assert (test_point_count == 1);
	float centre_h, centre_v; EditorUI_ScreenToWorld (220 + 380, 54 + 322, &centre_h, &centre_v);
	ExpectNear (test_points[0][0], floorf (centre_h / 16 + 0.5f) * 16); ExpectNear (test_points[0][1], floorf (centre_v / 16 + 0.5f) * 16);

	/* A menu can be opened by title, in any letter case, and closed again. */
	assert (EditorControls_OpenMenu ("edit") && EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Undo") && !Shown ("Save"));
	assert (EditorControls_OpenMenu ("File")); DrawShell (); assert (Shown ("Save") && !Shown ("Undo"));
	assert (!EditorControls_OpenMenu ("Nonsense") && !EditorControls_BlocksEditor ());
	assert (EditorControls_OpenMenu ("Map") && !EditorControls_OpenMenu (NULL) && !EditorControls_BlocksEditor ());
	/* The toolbar: the button of the active tool is lit. Buttons are 56
	 * wide, 58 apart from x 6: Select, Box, Face, Vertex, Edge, Knife, Merge. */
	cb_context_t *drawing = (cb_context_t *)(uintptr_t)1;
	test_point_selected = -1; selected = 0;
	Press (208, 39); assert (EditorActions_Checked (Act ("tool.vertex")));
	Press (150, 39); assert (EditorActions_Checked (Act ("tool.vertex"))); /* Face is disabled here */
	Press (92, 39); assert (EditorActions_Checked (Act ("tool.box")) && !EditorActions_Checked (Act ("tool.vertex")));
	Press (34, 39); assert (EditorActions_Checked (Act ("tool.select")) && !EditorActions_Checked (Act ("tool.box")));
	Key ('4'); Press (324, 39); assert (EditorActions_Checked (Act ("tool.knife")));
	Press (150, 39); assert (EditorActions_Checked (Act ("tool.face")));
	Mouse (500, 400); checked_button_fills = 0; EditorControls_Draw (drawing);
	assert (checked_button_fills == 2); /* the Face tool and the 3D view */
	Press (34, 39); Key ('1');
	/* Play in the middle of the toolbar runs the map. */
	actions = 0; Press (640, 39); assert (actions == 1 << EDITOR_UI_PLAY);
	/* A press on the toolbar, the Hierarchy or the status bar is not a press on the scene. */
	selected = -1; Press (500, 39); Press (30, 300); Press (400, 710); assert (selected == -1);
	Click (K_SHIFT, true); Mouse (30, 300); Click (K_MOUSE1, true); Mouse (60, 340); Click (K_MOUSE1, false); Click (K_SHIFT, false);
	assert (count == 1);
	EditorUI_SetActive (false);

	/* Twice the scale, twice the sizes. */
	glwidth = 2560; glheight = 1440; EditorUI_SetScale (2); InitOrtho (); View ('1');
	EditorUI_GetViewport (got); assert (got[0] == 440 && got[1] == 108 && got[2] == 1520 && got[3] == 1288);
	/* The stub font does not grow with the scale, so rows are 28 pixels here: Save is the third. */
	actions = 0; Press (40, 24); Press (40, 126); assert (actions == 1 << EDITOR_UI_SAVE);
	EditorUI_SetActive (false); EditorUI_SetScale (0);

	/* A narrow window drops the toolbar and the Hierarchy and floats the inspector, which
	 * then shows only while something it can edit is selected. */
	glwidth = 640; glheight = 480; InitOrtho (); View ('1');
	EditorUI_GetViewport (got); assert (got[0] == 0 && got[1] == 24 && got[2] == 640 && got[3] == 434);
	DrawShell (); assert (Shown ("File") && !Shown ("Select") && !Shown ("PROPERTIES") && !Shown ("Hierarchy"));
	actions = 0; Press (20, 12); Press (20, 78); assert (actions == 1 << EDITOR_UI_SAVE);
	EditorControls_SetChrome (&legacy_chrome); EditorUI_SetActive (false);
}
/* File commands. The fake session below records what the dialogs ask of it. */
static struct
{
	qboolean dirty, save_fails;
	char name[80], opened[80], saved[80];
	int news, opens, saves, save_as, overwrites;
	const char *maps[8], *recent[4];
	size_t map_count, recent_count;
} doc;
static qboolean DocDirty (void *ctx) { (void)ctx; return doc.dirty; }
static const char *DocName (void *ctx) { (void)ctx; return doc.name; }
static size_t DocMaps (void *ctx, const char **names, size_t capacity)
{ (void)ctx; size_t n = doc.map_count < capacity ? doc.map_count : capacity; for (size_t i = 0; i < n; ++i) names[i] = doc.maps[i]; return n; }
static size_t DocRecent (void *ctx, const char **names, size_t capacity)
{ (void)ctx; size_t n = doc.recent_count < capacity ? doc.recent_count : capacity; for (size_t i = 0; i < n; ++i) names[i] = doc.recent[i]; return n; }
static qboolean DocNew (void *ctx) { (void)ctx; ++doc.news; doc.dirty = false; doc.name[0] = 0; return true; }
static qboolean DocOpen (void *ctx, const char *name)
{ (void)ctx; ++doc.opens; q_strlcpy (doc.opened, name, sizeof (doc.opened)); q_strlcpy (doc.name, name, sizeof (doc.name)); doc.dirty = false; return true; }
static qboolean DocSaveAs (void *ctx, const char *name, qboolean overwrite)
{
	(void)ctx; ++doc.save_as; doc.overwrites += overwrite;
	if (doc.save_fails) return false;
	q_strlcpy (doc.saved, name, sizeof (doc.saved)); q_strlcpy (doc.name, name, sizeof (doc.name)); doc.dirty = false; return true;
}
static void DocAction (void *ctx, editor_ui_action_t action)
{
	(void)ctx;
	if (action == EDITOR_UI_SAVE) { ++doc.saves; if (!doc.save_fails) doc.dirty = false; }
}
static void InitDocuments (void)
{
	editor_ui_adapter_t api = {0};
	api.brush_count = BrushCount; api.brush_bounds = Bounds; api.selected = Selected; api.select = SelectWithPoints;
	api.brush_face_count = FaceCount; api.brush_face_vertices = FaceVertices; api.status = SessionStatus;
	api.sector_mode = SectorMode; api.sector_revision = SectorRevision; api.action = DocAction;
	api.document_dirty = DocDirty; api.document_name = DocName; api.map_names = DocMaps; api.recent_maps = DocRecent;
	api.document_new = DocNew; api.document_open = DocOpen; api.document_save_as = DocSaveAs;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api);
	const vec3_t origin = {0, 0, 32}; EditorUI_Focus (origin); EditorUI_SetActive (true);
	count = 0; selected = test_point_selected = -1; test_point_count = 0; sector_document = true;
	memset (&doc, 0, sizeof (doc));
	doc.maps[0] = "alpha"; doc.maps[1] = "beta"; doc.maps[2] = "gamma"; doc.map_count = 3;
	View ('1');
}
static void Chord (int key, qboolean shift)
{
	Click (K_CTRL, true); if (shift) Click (K_SHIFT, true);
	Key (key);
	if (shift) Click (K_SHIFT, false);
	Click (K_CTRL, false);
}
static void Escape (void)
{
	assert (EditorControls_Cancel ()); EditorControls_EscapeReleased (); EditorUI_Update ();
}
/* At 1280x720 the prompt is 360x92, centred, with its buttons right-aligned
 * on the bottom row; the file dialog is 380x320 with 14-pixel list rows. */
enum { PROMPT_Y = 390, PROMPT_FIRST = 628, PROMPT_SECOND = 702, PROMPT_THIRD = 776,
	FILE_BUTTON_Y = 504, FILE_ACCEPT = 712, FILE_CANCEL = 786, FILE_LIST_X = 600, FILE_LIST_Y = 228, FILE_SAVE_LIST_Y = 250 };
static void TestFileCommands (void)
{
	EditorControls_SetChrome (NULL); glwidth = 1280; glheight = 720; EditorUI_SetScale (0);
	InitDocuments ();
	/* The name and a mark for unsaved changes sit beside the menus. */
	DrawShell (); assert (Shown ("    untitled"));
	q_strlcpy (doc.name, "alpha", sizeof (doc.name)); doc.dirty = true; EditorUI_Update ();
	DrawShell (); assert (Shown ("    alpha *"));

	/* New with nothing to lose just happens. */
	doc.dirty = false; Chord ('n', false); assert (doc.news == 1 && !EditorControls_BlocksEditor ());
	/* With unsaved changes it asks first. Cancel, by button or Escape, drops it. */
	q_strlcpy (doc.name, "alpha", sizeof (doc.name)); doc.dirty = true;
	Chord ('n', false); assert (doc.news == 1 && EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Unsaved changes") && Shown ("Save changes to alpha?") && Shown ("Save") && Shown ("Discard") && Shown ("Cancel"));
	Press (PROMPT_THIRD, PROMPT_Y); assert (!EditorControls_BlocksEditor () && doc.news == 1 && !doc.saves && doc.dirty);
	Chord ('n', false); Escape (); assert (!EditorControls_BlocksEditor () && doc.news == 1);
	/* ...and the dropped request stays dropped when the map is saved later. */
	Chord ('s', false); assert (doc.saves == 1 && !doc.dirty && doc.news == 1);
	/* Discard goes ahead without saving. */
	doc.dirty = true; q_strlcpy (doc.name, "alpha", sizeof (doc.name));
	Chord ('n', false); Press (PROMPT_SECOND, PROMPT_Y); assert (doc.news == 2 && doc.saves == 1 && !EditorControls_BlocksEditor ());
	/* Save saves and then goes ahead; if the save fails, it does not. */
	doc.dirty = true; q_strlcpy (doc.name, "alpha", sizeof (doc.name));
	Chord ('n', false); Press (PROMPT_FIRST, PROMPT_Y); assert (doc.saves == 2 && doc.news == 3 && !EditorControls_BlocksEditor ());
	doc.dirty = true; q_strlcpy (doc.name, "alpha", sizeof (doc.name)); doc.save_fails = true;
	Chord ('n', false); Press (PROMPT_FIRST, PROMPT_Y); assert (doc.saves == 3 && doc.news == 3 && doc.dirty && !EditorControls_BlocksEditor ());
	doc.save_fails = false;

	/* A map that has never been saved goes through Save As, then carries on. */
	doc.name[0] = 0; doc.dirty = true;
	Chord ('n', false); DrawShell (); assert (Shown ("Save changes to this new map?"));
	Press (PROMPT_FIRST, PROMPT_Y); assert (EditorControls_BlocksEditor () && EditorControls_WantsText ());
	DrawShell (); assert (Shown ("Save map as") && Shown ("Name:") && Shown ("alpha") && Shown ("gamma"));
	assert (EditorControls_TextInput ("fresh")); Key (K_ENTER);
	assert (doc.save_as == 1 && !strcmp (doc.saved, "fresh") && !doc.overwrites && doc.news == 4 && !EditorControls_BlocksEditor ());
	/* Cancelling that Save As cancels the New as well. */
	doc.name[0] = 0; doc.dirty = true;
	Chord ('n', false); Press (PROMPT_FIRST, PROMPT_Y); Press (FILE_CANCEL, FILE_BUTTON_Y);
	assert (!EditorControls_BlocksEditor () && doc.news == 4 && doc.save_as == 1);
	q_strlcpy (doc.name, "fresh", sizeof (doc.name)); doc.dirty = false; Chord ('s', false); assert (doc.saves == 4 && doc.news == 4);

	/* Save on a map without a name asks for one; an unusable name is refused. */
	doc.name[0] = 0; doc.dirty = true;
	Chord ('s', false); assert (EditorControls_BlocksEditor () && doc.saves == 4);
	assert (EditorControls_TextInput ("bad name!")); Key (K_ENTER);
	assert (doc.save_as == 1 && EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Use letters, numbers, _ and - in the name"));
	for (int i = 0; i < 9; ++i) Key (K_BACKSPACE);
	Key (K_ENTER); assert (doc.save_as == 1 && EditorControls_BlocksEditor ()); /* empty */
	/* Picking a map in the list proposes its name; using it means replacing that map. */
	Press (FILE_LIST_X, FILE_SAVE_LIST_Y + 14 + 7); /* second row: beta */
	Press (FILE_ACCEPT, FILE_BUTTON_Y); assert (doc.save_as == 1 && EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Replace map") && Shown ("Replace the existing map beta?") && Shown ("Replace") && !Shown ("Discard"));
	Press (PROMPT_THIRD, PROMPT_Y); assert (doc.save_as == 1 && EditorControls_BlocksEditor ()); /* Cancel: back in Save As */
	DrawShell (); assert (Shown ("Save map as"));
	Press (FILE_ACCEPT, FILE_BUTTON_Y); Press (PROMPT_SECOND, PROMPT_Y); /* Replace */
	assert (doc.save_as == 2 && doc.overwrites == 1 && !strcmp (doc.saved, "beta") && !EditorControls_BlocksEditor ());
	/* Save As under the map's own name is an ordinary save, with no question. */
	doc.dirty = true; Chord ('s', true); assert (EditorControls_BlocksEditor ());
	Press (FILE_ACCEPT, FILE_BUTTON_Y); assert (doc.save_as == 3 && doc.overwrites == 1 && !EditorControls_BlocksEditor ());
	/* A failed save keeps the dialog open and says so. */
	doc.dirty = true; doc.save_fails = true; Chord ('s', true); Press (FILE_ACCEPT, FILE_BUTTON_Y);
	assert (doc.save_as == 4 && EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("The map could not be saved; see the status bar"));
	Escape (); doc.save_fails = false; assert (!EditorControls_BlocksEditor ());

	/* Open lists the maps, with the current one selected; Enter or a double-click opens. */
	doc.dirty = false; Chord ('o', false); assert (EditorControls_BlocksEditor () && !EditorControls_WantsText ());
	DrawShell (); assert (Shown ("Open map") && Shown ("Open") && !Shown ("Name:") && Shown ("alpha") && Shown ("beta") && Shown ("gamma"));
	Key (K_DOWNARROW); Key (K_ENTER); /* from beta, the current map, to gamma */
	assert (doc.opens == 1 && !strcmp (doc.opened, "gamma") && !EditorControls_BlocksEditor ());
	Chord ('o', false); Press (FILE_LIST_X, FILE_LIST_Y + 7); Press (FILE_ACCEPT, FILE_BUTTON_Y);
	assert (doc.opens == 2 && !strcmp (doc.opened, "alpha"));
	Chord ('o', false); Press (FILE_LIST_X, FILE_LIST_Y + 14 + 7); Press (FILE_LIST_X, FILE_LIST_Y + 14 + 7);
	assert (doc.opens == 3 && !strcmp (doc.opened, "beta") && !EditorControls_BlocksEditor ());
	Chord ('o', false); Press (FILE_CANCEL, FILE_BUTTON_Y); assert (doc.opens == 3 && !EditorControls_BlocksEditor ());
	/* With unsaved changes it asks first, then shows the list. */
	doc.dirty = true; Chord ('o', false); DrawShell (); assert (Shown ("Save changes to beta?") && !Shown ("Open map"));
	Press (PROMPT_SECOND, PROMPT_Y); DrawShell (); assert (Shown ("Open map") && EditorControls_BlocksEditor ());
	Escape (); assert (doc.opens == 3);
	/* An empty folder says so, and Open with nothing chosen does nothing. */
	doc.map_count = 0; doc.dirty = false; doc.name[0] = 0; Chord ('o', false);
	DrawShell (); assert (Shown ("There are no maps in this game's maps folder"));
	Press (FILE_ACCEPT, FILE_BUTTON_Y); assert (doc.opens == 3 && EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Choose a map to open"));
	Escape (); doc.map_count = 3;

	/* Recent maps are items at the foot of the File menu, absent while there are none. */
	Press (20, 12); DrawShell (); assert (Shown ("Save As...") && !Shown ("gamma")); Escape ();
	doc.recent[0] = "gamma"; doc.recent[1] = "alpha"; doc.recent_count = 2; EditorUI_Update ();
	Press (20, 12); DrawShell (); assert (Shown ("gamma") && Shown ("alpha"));
	Press (20, 123); assert (doc.opens == 4 && !strcmp (doc.opened, "gamma") && !EditorControls_BlocksEditor ());
	doc.dirty = true; Press (20, 12); Press (20, 143);
	assert (doc.opens == 4 && EditorControls_BlocksEditor ()); /* the prompt, since there are changes */
	Press (PROMPT_SECOND, PROMPT_Y); assert (doc.opens == 5 && !strcmp (doc.opened, "alpha"));
	/* While a dialog is up, nothing starts another command: not a shortcut,
	 * and not an action run some other way, as from the console. */
	doc.dirty = true; Chord ('n', false); int news = doc.news, saves = doc.saves;
	Chord ('o', false); Chord ('s', false); Chord ('n', false); assert (doc.news == news && doc.opens == 5);
	EditorActions_Run (Act ("file.open")); EditorActions_Run (Act ("file.save")); EditorActions_Run (Act ("file.save_as")); EditorActions_Run (Act ("recent.1"));
	DrawShell (); assert (Shown ("Unsaved changes") && !Shown ("Open map") && !Shown ("Save map as") && doc.saves == saves && doc.opens == 5);
	/* The prompt is still the one for New: Discard makes a new map. */
	Press (PROMPT_SECOND, PROMPT_Y); assert (doc.news == news + 1 && doc.opens == 5 && !EditorControls_BlocksEditor ());
	EditorControls_SetChrome (&legacy_chrome); EditorUI_SetActive (false);
}
/* The command palette and the shortcut list, both built from the registry. */
static void TypeText (const char *text) { assert (EditorControls_TextInput (text)); EditorUI_Update (); }
static void TestPaletteAndShortcuts (void)
{
	char title[160], keys[64];
	EditorControls_SetChrome (NULL); glwidth = 1280; glheight = 720; EditorUI_SetScale (0);
	InitDocuments (); count = 1; selected = 0;
	/* Ctrl+Shift+P opens it with the filter focused. It offers every action
	 * that can run now, by menu and name with its keys, and no others. */
	Chord ('p', true); assert (EditorControls_BlocksEditor () && EditorControls_WantsText ());
	DrawShell (); assert (Shown ("File: New") && Shown ("Ctrl+N") && Shown ("File: Open...") && Shown ("Edit: Redo") && Shown ("Ctrl+Y, Ctrl+Shift+Z"));
	Escape ();
	/* The list is longer than the box, so look each action up by its
	 * identifier: it is offered exactly when it has a label and is enabled. */
	int offered = 0;
	for (size_t i = 0; i < EditorActions_Count (); ++i)
	{
		const editor_action_t *action = EditorActions_Get (i);
		EditorDialogs_ActionTitle (action, title, sizeof (title));
		const qboolean expect = *action->label && EditorActions_Enabled (action) && strcmp (action->id, "help.palette");
		Chord ('p', true); TypeText (action->id); DrawShell ();
		assert (Shown (title) == expect);
		if (expect && EditorUI_FormatShortcut (action, 0, keys, sizeof (keys)) && strcmp (action->id, "edit.redo") && strcmp (action->id, "map.play")) assert (Shown (keys));
		offered += expect;
		Escape ();
	}
	assert (offered >= 20 && !EditorActions_Enabled (Act ("tool.face")) && !EditorActions_Enabled (Act ("face.link"))); /* some are not offered */
	Chord ('p', true);
	/* Typing narrows the list; words match anywhere, in any case and order. */
	TypeText ("vert"); DrawShell (); assert (Shown ("Tools: Vertex Tool") && !Shown ("File: Open...") && !Shown ("Tools: Select Tool"));
	Key (K_ENTER); assert (!EditorControls_BlocksEditor () && EditorActions_Checked (Act ("tool.vertex")));
	Chord ('p', true); TypeText ("TOOL sel"); DrawShell (); assert (Shown ("Tools: Select Tool") && !Shown ("Tools: Vertex Tool"));
	Key (K_ENTER); assert (EditorActions_Checked (Act ("tool.select")));
	Chord ('p', true); TypeText ("nudge_back"); DrawShell (); /* a word only the identifier has */
	assert (Shown ("Edit: Move Along View Axis -") && !Shown ("Edit: Move Along View Axis +") && !Shown ("Edit: Delete"));
	Escape (); assert (!EditorControls_BlocksEditor ());
	/* The arrow keys choose among the matches while the filter keeps the focus. */
	Chord ('p', true); TypeText ("view."); DrawShell (); assert (!Shown ("Edit: Extend Along View Axis"));
	assert (Shown ("View: 3D View") && Shown ("View: Top View") && Shown ("View: Front View") && Shown ("View: Right View") && Shown ("View: Next View"));
	Key (K_DOWNARROW); Key (K_DOWNARROW); Key (K_UPARROW); Key (K_DOWNARROW); assert (EditorControls_WantsText ());
	Key (K_ENTER); assert (EditorUI_GetView () == EDITOR_VIEW_FRONT && !EditorControls_BlocksEditor ()); /* third of the six */
	Key ('1');
	/* Entries that begin with the text come before those that only contain
	 * it: "view" finds the View menu's 3D View ahead of Edit's "...View Axis". */
	Chord ('p', true); TypeText ("view"); DrawShell (); assert (Shown ("Edit: Extend Along View Axis") && Shown ("View: 3D View"));
	Key (K_ENTER); assert (EditorUI_GetView () == EDITOR_VIEW_PERSPECTIVE);
	Key ('1');
	/* The first match is chosen without any arrow key; nothing matching does nothing. */
	Chord ('p', true); TypeText ("right v"); Key (K_ENTER); assert (EditorUI_GetView () == EDITOR_VIEW_RIGHT);
	Key ('1'); Chord ('p', true); TypeText ("zzz"); DrawShell (); assert (!Shown ("View: Top View"));
	Key (K_ENTER); Key (K_DOWNARROW); assert (EditorControls_BlocksEditor () && EditorUI_GetView () == EDITOR_VIEW_TOP);
	/* Deleting the text brings the matches back. */
	Key (K_BACKSPACE); Key (K_BACKSPACE); Key (K_BACKSPACE); EditorUI_Update (); DrawShell (); assert (Shown ("View: Top View") && Shown ("File: New"));
	Escape ();
	/* An action that opens a dialog works from the palette, which closes first. */
	doc.dirty = false; Chord ('p', true); TypeText ("open..."); Key (K_ENTER);
	DrawShell (); assert (EditorControls_BlocksEditor () && Shown ("Open map") && !Shown ("View: Top View"));
	Escape ();
	/* A placement command from the palette aims at the middle of the view. */
	InitOrtho (); View ('1'); test_point_count = 0;
	Mouse (200, 200); Chord ('p', true); TypeText ("create light"); Key (K_ENTER); assert (test_point_count == 1);
	float centre_h, centre_v, got[4]; EditorUI_GetViewport (got);
	EditorUI_ScreenToWorld (got[0] + got[2] * 0.5f, got[1] + got[3] * 0.5f, &centre_h, &centre_v);
	ExpectNear (test_points[0][0], floorf (centre_h / 16 + 0.5f) * 16); ExpectNear (test_points[0][1], floorf (centre_v / 16 + 0.5f) * 16);
	/* It does not open over a dialog, by key or otherwise. */
	InitDocuments (); doc.dirty = true; Chord ('n', false); Chord ('p', true); EditorActions_Run (Act ("help.palette")); EditorActions_Run (Act ("help.shortcuts"));
	DrawShell (); assert (Shown ("Unsaved changes") && !Shown ("File: New") && !Shown ("Keyboard shortcuts"));
	Escape ();

	/* F1 lists every action, available or not, with all its keys, then the
	 * pointer and camera controls. */
	Key (K_F1); assert (EditorControls_BlocksEditor ());
	DrawShell (); assert (Shown ("Keyboard shortcuts") && Shown ("Close"));
	/* The list scrolls, so check its contents row by row from the top. */
	int rows = 0;
	for (size_t i = 0; i < EditorActions_Count (); ++i) rows += *EditorActions_Get (i)->label != 0;
	const char *what, *input; int direct = 0;
	while (EditorDialogs_DirectInput ((size_t)direct, &what, &input)) { assert (*what && *input); ++direct; }
	assert (direct >= 8 && !EditorDialogs_DirectInput ((size_t)direct, &what, &input));
	assert (Shown ("File: New") && Shown ("Ctrl+N") && Shown ("File: Save As...") && Shown ("Ctrl+Shift+S"));
	/* Unlike the palette, it includes what cannot run now, such as the Face tool in a 2D view. */
	assert (!EditorActions_Enabled (Act ("tool.face")) && Shown ("Tools: Face Tool") && Shown ("F"));
	for (int i = 0; i < rows + direct; ++i) Key (K_DOWNARROW); /* walk to the end; the last rows come into view */
	DrawShell (); assert (Shown ("Console") && Shown ("Shift+Esc") && Shown ("2D views: zoom") && !Shown ("File: New"));
	Key (K_HOME); DrawShell (); assert (Shown ("File: New"));
	Escape (); assert (!EditorControls_BlocksEditor ());
	EditorActions_Run (Act ("help.shortcuts")); assert (EditorControls_BlocksEditor ()); Escape ();
	EditorControls_SetChrome (&legacy_chrome); EditorUI_SetActive (false);
}
/* docs/editor-shortcuts.md is written from the registry by this program and
 * compared with it on every test run, so it cannot go stale unnoticed. */
static size_t ShortcutDocument (char *out, size_t size)
{
	size_t used = 0;
#define EMIT(...) do { int n = snprintf (out + used, size - used, __VA_ARGS__); assert (n >= 0 && (size_t)n < size - used); used += (size_t)n; } while (0)
	InitOrtho ();
	EMIT ("# Editor shortcuts\n\n");
	EMIT ("This file is generated from the editor's action registry. Regenerate it with\n"
		"`editor_orthographic_ui_test --write-shortcuts docs/editor-shortcuts.md` from a build\n"
		"directory; the test suite fails while it is out of date. Do not edit it by hand.\n\n");
	EMIT ("Every command is an action. In the editor, **Help > Command Palette...** searches them and\n"
		"**Help > Keyboard Shortcuts** lists them. In the console, `editor_actions` prints the list and\n"
		"`editor_action <id>` runs one.\n\n");
	EMIT ("| Menu | Command | Shortcut | Action |\n| --- | --- | --- | --- |\n");
	for (size_t i = 0; i < EditorActions_Count (); ++i)
	{
		const editor_action_t *action = EditorActions_Get (i);
		char first[32], second[32], recent[32];
		EditorUI_FormatShortcut (action, 0, first, sizeof (first)); EditorUI_FormatShortcut (action, 1, second, sizeof (second));
		snprintf (recent, sizeof (recent), "Recent map %s", strrchr (action->id, '.') + 1);
		EMIT ("| %s | %s | ", action->menu, *action->label ? action->label : recent);
		if (*first) EMIT ("`%s`", first);
		if (*second) EMIT (", `%s`", second);
		EMIT (" | `%s` |\n", action->id);
	}
	EMIT ("\n## Pointer and camera\n\nThese are direct input rather than actions.\n\n| Control | Input |\n| --- | --- |\n");
	const char *what, *input;
	for (size_t i = 0; EditorDialogs_DirectInput (i, &what, &input); ++i) EMIT ("| %s | %s |\n", what, input);
#undef EMIT
	EditorUI_SetActive (false);
	return used;
}
static int ShortcutDocumentFile (const char *path, qboolean write)
{
	static char expected[16384], actual[16384];
	const size_t size = ShortcutDocument (expected, sizeof (expected));
	FILE *file = fopen (path, write ? "wb" : "rb");
	if (!file) { fprintf (stderr, "cannot open %s\n", path); return 1; }
	if (write)
	{
		const qboolean ok = fwrite (expected, 1, size, file) == size;
		return fclose (file) || !ok;
	}
	const size_t got = fread (actual, 1, sizeof (actual) - 1, file); fclose (file); actual[got] = 0;
	if (got == size && !memcmp (expected, actual, size)) return 0;
	fprintf (stderr, "%s is out of date with the editor's actions; regenerate it with --write-shortcuts\n", path);
	return 1;
}
static void TestInspector (void)
{
	glwidth = 1280; glheight = 720; inspector_test_enabled = true;
	InitOrtho (); View ('1'); count = 1; selected = 0; test_prop_type = 1;
	inspector_collision = true; inspector_changes = 0; EditorUI_Update ();
	Mouse (1170, 105); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!inspector_collision && inspector_changes == 1 && selected == 0);
	Key (K_SPACE); assert (inspector_collision && inspector_changes == 2 && selected == 0);
	/* Changing the source while a click is held must not apply it to a stale selection. */
	Mouse (1170, 105); Click (K_MOUSE1, true); ++sector_revision; Click (K_MOUSE1, false);
	assert (inspector_collision && inspector_changes == 2 && selected == 0);
	/* Panel surface captures right-button panning and wheel input. */
	float h0, v0, h1, v1;
	EditorUI_ScreenToWorld (640, 368, &h0, &v0);
	Mouse (1100, 130); Click (K_MOUSE2, true); Mouse (1110, 140); Click (K_MOUSE2, false);
	EditorUI_ScreenToWorld (640, 368, &h1, &v1); ExpectNear (h1, h0); ExpectNear (v1, v0);
	EditorUI_ScreenToWorld (656, 368, &h0, &v0);
	Click (K_MWHEELUP, true); Click (K_MWHEELUP, false);
	EditorUI_ScreenToWorld (656, 368, &h1, &v1); ExpectNear (h1, h0); ExpectNear (v1, v0);
	EditorUI_ScreenToWorld (640, 368, &h0, &v0);
	Key ('i'); Mouse (1170, 105); Click (K_MOUSE2, true); Mouse (1186, 105); Click (K_MOUSE2, false);
	EditorUI_ScreenToWorld (640, 368, &h1, &v1); assert (h1 < h0); ExpectNear (v1, v0);
	Key ('i'); View ('4'); Mouse (1170, 105); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!inspector_collision && inspector_changes == 3 && selected == 0);
	/* World script is edited as one undoable action on Enter, and a revision
	 * change while the field has focus must reject the stale edit. */
	test_prop_type = 0; inspector_script[0] = 0; inspector_script_changes = 0; EditorUI_Update ();
	Mouse (1100, 112); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorControls_TextInput ("scripts/ripple.qs")); Key (K_ENTER);
	assert (!strcmp (inspector_script, "scripts/ripple.qs") && inspector_script_changes == 1);
	EditorUI_Update (); Mouse (1100, 112); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorControls_TextInput ("x")); ++sector_revision; Key (K_ENTER);
	assert (!strcmp (inspector_script, "scripts/ripple.qs") && inspector_script_changes == 1);
	/* Brush maps expose the same world property through the inspector. */
	sector_document = false; EditorUI_Update ();
	editor_inspector_state_t brush; EditorUI_GetInspectorState (&brush);
	assert (brush.kind == EDITOR_INSPECT_BRUSH && brush.script_supported);
	assert (EditorUI_SetInspectorScript (&brush, "scripts/brush.qs"));
	assert (!strcmp (inspector_script, "scripts/brush.qs") && inspector_script_changes == 2);
	EditorUI_SetActive (false); inspector_test_enabled = false; glwidth = 640; glheight = 480;
}
/* Node markers: a click on one selects the node and unselects the map, a
 * drag moves its Transform origin (marking the node document changed), the
 * nearer of a marker and a point entity wins, and Ctrl+click toggles. */
static editor_comp_transform_t *NodeTransform (editor_node_id_t id)
{
	return EditorNode_GetComponent (EditorNode_Get (EditorNodeUI_Document (), id), EDITOR_COMP_TRANSFORM);
}
static void TestNodeMarkers (int key, int horizontal, int vertical, int hidden)
{
	InitOrtho (); View (key);
	EditorNodeUI_Init (); EditorNodeUI_Clear ();
	float at[3] = {0, 0, 0}; at[horizontal] = 16; at[vertical] = 48; at[hidden] = 5;
	const editor_node_id_t id = EditorNodeUI_PlacePoint ("door", at, EDITOR_NODE_NONE);
	EditorNodeInspector_Select (EDITOR_NODE_NONE); EditorNodeUI_MarkSaved (); EditorNodeUI_HistoryClear ();
	test_point_count = 1; test_point_selected = -1;
	for (int i = 0; i < 3; ++i) test_points[0][i] = at[i];
	test_points[0][horizontal] += 5; /* a point entity near the node, not on it */
	selected = 0; EditorUI_Update ();
	int x, y; Pixel (16, 48, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true);
	assert (EditorNodeInspector_Selected () == id && test_point_selected == -1 && selected == -1);
	Pixel (48, 64, &x, &y); Mouse (x, y); Click (K_MOUSE1, false);
	assert (EditorNodeUI_Dirty () && test_point_moves == 0);
	ExpectNear (NodeTransform (id)->origin[horizontal], 48); ExpectNear (NodeTransform (id)->origin[vertical], 64);
	ExpectNear (NodeTransform (id)->origin[hidden], 5);
	/* the drag was one undo step */
	{ editor_node_id_t undone = EDITOR_NODE_NONE;
		assert (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NODE && undone == id);
		ExpectNear (NodeTransform (id)->origin[horizontal], 16); ExpectNear (NodeTransform (id)->origin[vertical], 48);
		assert (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NONE);
		assert (EditorNodeUI_HistoryPop (true, &undone) == EDITOR_HISTORY_NODE);
		ExpectNear (NodeTransform (id)->origin[horizontal], 48); }
	/* the point entity is the nearer now: it is picked and the node let go */
	EditorUI_Update (); Pixel (21, 48, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (test_point_selected == 0 && EditorNodeInspector_Selected () == EDITOR_NODE_NONE);
	/* Ctrl+click toggles the node and leaves the map's selection */
	EditorUI_Update (); Pixel (48, 64, &x, &y); Mouse (x, y);
	Click (K_CTRL, true); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorNodeInspector_Selected () == id && test_point_selected == 0);
	EditorUI_Update (); Click (K_MOUSE1, true); Click (K_MOUSE1, false); Click (K_CTRL, false);
	assert (EditorNodeInspector_Selected () == EDITOR_NODE_NONE && test_point_selected == 0);
	EditorNodeUI_Clear (); EditorUI_Update ();
}
/* Delete with a node selected and nothing of the map: the node, one undo
 * step. With something of the map selected, Delete is the map's as before. */
static void TestNodeDelete (void)
{
	InitOrtho (); View ('1');
	EditorNodeUI_Init (); EditorNodeUI_Clear ();
	const float at[3] = {16, 48, 0};
	const editor_node_id_t id = EditorNodeUI_PlacePoint ("door", at, EDITOR_NODE_NONE);
	EditorNodeUI_MakeGrabbable (id, EDITOR_JOINT_REVOLUTE);
	EditorNodeUI_HistoryClear ();
	EditorNodeInspector_Select (id); selected = -1; test_point_selected = -1; count = 1; EditorUI_Update ();
	Key (K_DEL);
	assert (!EditorNode_Get (EditorNodeUI_Document (), id) && EditorNodeInspector_Selected () == EDITOR_NODE_NONE && count == 1);
	editor_node_id_t undone = EDITOR_NODE_NONE;
	assert (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NODE && undone == id && EditorNode_Get (EditorNodeUI_Document (), id));
	assert (EditorNode_GetComponent (EditorNode_Get (EditorNodeUI_Document (), id), EDITOR_COMP_PHYSICS_JOINT));
	assert (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NONE);
	/* the map's selection wins */
	EditorNodeInspector_Select (id); selected = 0; EditorUI_Update ();
	Key (K_DEL);
	assert (count == 0 && EditorNode_Get (EditorNodeUI_Document (), id));
	EditorNodeUI_Clear (); EditorUI_Update ();
}
int main (int argc, char **argv)
{
	EditorControls_SetChrome (&legacy_chrome);
	if (argc == 3 && !strcmp (argv[1], "--write-shortcuts")) return ShortcutDocumentFile (argv[2], true);
	if (argc == 3 && !strcmp (argv[1], "--check-shortcuts") && ShortcutDocumentFile (argv[2], false)) return 1;
	TestViewCycleAndProjection ();
	TestPointDrag ('1', 0, 1, 2); TestPointDrag ('2', 0, 2, 1); TestPointDrag ('3', 1, 2, 0);
	TestSectorMove ('1', 0, 1, 2); TestSectorMove ('2', 0, 2, 1); TestSectorMove ('3', 1, 2, 0);
	TestSectorResize ('1', 0, 1, 2); TestSectorResize ('2', 0, 2, 1); TestSectorResize ('3', 1, 2, 0);
	TestVertexDrag ('1', 0, 1, 2); TestVertexDrag ('2', 0, 2, 1); TestVertexDrag ('3', 1, 2, 0);
	TestVertexWeld ('2', 0, 2, 1, true, false); TestVertexWeld ('2', 0, 2, 1, false, false); TestVertexWeld ('2', 0, 2, 1, true, true);
	TestVertexWeld ('3', 1, 2, 0, true, false); TestVertexWeld ('3', 1, 2, 0, false, false); TestVertexWeld ('3', 1, 2, 0, true, true);
	TestCreate ('1', 0, 1, 2, 37); TestCreate ('2', 0, 2, 1, 23); TestCreate ('3', 1, 2, 0, 11);
	TestLightCreate ('1', 0, 1, 2, 85); TestLightCreate ('2', 0, 2, 1, 23); TestLightCreate ('3', 1, 2, 0, 11);
	TestGrid ();
	TestFarCoordinates ();
	TestVisibleSourceEdges ();
	TestToolbar ();
	TestScaledInterface ();
	TestViewportRectangle ();
	TestActionRegistry ();
	TestShell ();
	TestFileCommands ();
	TestPaletteAndShortcuts ();
	TestPanZoomOddResolution ();
	TestInspector ();
	TestNodeDelete ();
	TestNodeMarkers ('1', 0, 1, 2); TestNodeMarkers ('2', 0, 2, 1); TestNodeMarkers ('3', 1, 2, 0);
	puts ("orthographic viewport interaction tests passed");
	return 0;
}
