/* Headless test of selecting several items in the editor viewport: building
 * the selection with Ctrl, moving and deleting it as a group, and showing
 * it. The document is a fake with boxes and point entities. */
#include "quakedef.h"
#include "editor_ui.h"
#include "editor_actions.h"
#include "editor_controls.h"
#include "editor_node_panels.h"
#include "editor_dialogs.h"
#include "editor_selection.h"
#include "editor_model_preview.h"
#include "editor_node_ui.h"
#include "editor_node_inspector.h"
#include "editor_node_fields.h"
#include <assert.h>
#include <stdarg.h>

int	   glwidth = 1280, glheight = 720;
double realtime;
static int mouse_x, mouse_y;

/* ---- Renderer stubs, recording what the scene draws ---- */
typedef struct { float x, y, alpha; int color; qboolean depth_write; } drawn_polygon_t;
typedef struct { float x, y, w, h; int color; } drawn_fill_t;
static drawn_polygon_t polygons[4096];
static drawn_fill_t	   fills[4096];
static int			   polygon_count, fill_count;
static char			   texts[256][96];
static float		   text_at[256][2];
static int			   text_count;

static qboolean no_projection; /* the 3D view cannot make a projection for the GPU */
void VectorMA (const vec3_t a, float scale, const vec3_t b, vec3_t out) { for (int i = 0; i < 3; ++i) out[i] = a[i] + scale * b[i]; }
void VectorScale (const vec3_t in, vec_t scale, vec3_t out) { for (int i = 0; i < 3; ++i) out[i] = in[i] * scale; }
void CrossProduct (const vec3_t a, const vec3_t b, vec3_t out)
{ out[0] = a[1] * b[2] - a[2] * b[1]; out[1] = a[2] * b[0] - a[0] * b[2]; out[2] = a[0] * b[1] - a[1] * b[0]; }
void IN_GetMousePos (int *x, int *y) { *x = mouse_x; *y = mouse_y; }
void GL_SetCanvas (cb_context_t *cbx, canvastype canvas) { (void)cbx; (void)canvas; }
void R_BindGraphicsPipeline (cb_context_t *cbx, graphics_pipeline_t pipeline) { (void)cbx; (void)pipeline; }
qboolean EditorModelPreview_Perspective (editor_model_view_t *view, int width, int height, int left, int top, int right_edge, int bottom,
	const vec3_t camera, const vec3_t forward, const vec3_t right, const vec3_t up, float focal)
{
	(void)width; (void)height; (void)left; (void)top; (void)right_edge; (void)bottom; (void)camera; (void)forward; (void)right; (void)up; (void)focal;
	memset (view, 0, sizeof (*view)); return !no_projection;
}
qboolean EditorModelPreview_Ortho (editor_model_view_t *view, int width, int height, int left, int top, int right, int bottom,
	const vec3_t center, int horizontal, int vertical, int depth, float zoom)
{
	(void)width; (void)height; (void)left; (void)top; (void)right; (void)bottom; (void)center; (void)horizontal; (void)vertical; (void)depth; (void)zoom;
	memset (view, 0, sizeof (*view)); return true;
}
qboolean EditorModelPreview_Draw (cb_context_t *cbx, const editor_map_model_t *placement, const editor_model_view_t *view)
{ (void)cbx; (void)placement; (void)view; return true; }
/* Thumbnails drawn in the material browser: which texture, and where. */
typedef struct { void *texture; float x, y, w, h; } drawn_texture_t;
static drawn_texture_t textures_drawn[64];
static int			   texture_count;
void Con_Printf (const char *fmt, ...) { (void)fmt; } /* editor_node_inspector.c */
void Draw_UITexture (cb_context_t *cbx, struct gltexture_s *texture, float x, float y, float w, float h, const float *clip)
{
	(void)cbx; (void)clip;
	if (texture_count < (int)countof (textures_drawn)) textures_drawn[texture_count++] = (drawn_texture_t){texture, x, y, w, h};
}
void Draw_FillRGBA (cb_context_t *cbx, float x, float y, float w, float h, float r, float g, float b, float a)
{ (void)cbx; (void)x; (void)y; (void)w; (void)h; (void)r; (void)g; (void)b; (void)a; }
void Draw_Fill (cb_context_t *cbx, float x, float y, float w, float h, int c, float a)
{
	(void)cbx; (void)a;
	if (fill_count < (int)countof (fills)) fills[fill_count++] = (drawn_fill_t){x, y, w, h, c};
}
void Draw_UIText (cb_context_t *cbx, float x, float y, float size, const char *str, const float *clip, float r, float g, float b, float a)
{
	(void)cbx; (void)size; (void)clip; (void)r; (void)g; (void)b; (void)a;
	if (text_count < (int)countof (texts)) { text_at[text_count][0] = x; text_at[text_count][1] = y; snprintf (texts[text_count++], sizeof (texts[0]), "%s", str); }
}
float Draw_UITextWidth (const char *text, size_t length, float size) { (void)text; (void)size; return 6.0f * length; }
float Draw_UILineHeight (float size) { (void)size; return 12; }
void Draw_EditorClearDepth (cb_context_t *cbx) { (void)cbx; }
void Draw_EditorPolygonDepth (cb_context_t *cbx, const float (*xyz)[3], int n, int color, float alpha, qboolean depth_write)
{
	(void)cbx;
	float x = 0, y = 0;
	for (int i = 0; i < n; ++i) { x += xyz[i][0]; y += xyz[i][1]; }
	if (n > 0 && polygon_count < (int)countof (polygons)) polygons[polygon_count++] = (drawn_polygon_t){x / n, y / n, alpha, color, depth_write};
}
/* The move gizmo's arrows are drawn in colours of their own. They are
 * recorded as 2000 for white and 2001 to 2003 for the X, Y and Z arrows. */
void Draw_EditorPolygonColor (cb_context_t *cbx, const float (*xyz)[3], int n, const float rgba[4], qboolean depth_write)
{
	(void)cbx;
	const int color = rgba[0] > 0.9f && rgba[1] > 0.9f && rgba[2] > 0.9f ? 2000 : rgba[0] > rgba[1] && rgba[0] > rgba[2] ? 2001 : rgba[1] > rgba[2] ? 2002 : 2003;
	float x = 0, y = 0;
	for (int i = 0; i < n; ++i) { x += xyz[i][0]; y += xyz[i][1]; }
	if (n > 0 && polygon_count < (int)countof (polygons)) polygons[polygon_count++] = (drawn_polygon_t){x / n, y / n, rgba[3], color, depth_write};
}
/* Faces drawn with a material's picture, from where they are in the world. */
typedef struct { void *texture; float xyz[4][3], st[4][2], rgb[3]; int count; } drawn_world_t;
static drawn_world_t world_drawn[64];
static int			 world_count, world_begins, world_ends, world_rect[4], flat_when_world_began;
static qboolean		 world_open;
void Draw_EditorWorldBegin (cb_context_t *cbx, const float projection[16], const int rect[4])
{
	(void)cbx; assert (projection && !world_open);
	world_open = true; ++world_begins; memcpy (world_rect, rect, sizeof (world_rect)); flat_when_world_began = polygon_count;
}
void Draw_EditorWorldPolygon (cb_context_t *cbx, struct gltexture_s *texture, const float (*xyz)[3], const float (*st)[2], int n, const float rgb[3])
{
	(void)cbx; assert (world_open && texture && n >= 3);
	if (world_count >= (int)countof (world_drawn)) return;
	drawn_world_t *drawn = &world_drawn[world_count++];
	drawn->texture = texture; drawn->count = n; memcpy (drawn->rgb, rgb, sizeof (drawn->rgb));
	for (int i = 0; i < n && i < 4; ++i) { memcpy (drawn->xyz[i], xyz[i], sizeof (drawn->xyz[i])); memcpy (drawn->st[i], st[i], sizeof (drawn->st[i])); }
}
void Draw_EditorWorldEnd (cb_context_t *cbx) { (void)cbx; assert (world_open); world_open = false; ++world_ends; }
size_t q_strlcpy (char *dst, const char *src, size_t size)
{
	size_t n = strlen (src);
	if (size) { size_t c = n < size - 1 ? n : size - 1; memcpy (dst, src, c); dst[c] = 0; }
	return n;
}
int q_snprintf (char *dst, size_t size, const char *fmt, ...)
{
	va_list ap; va_start (ap, fmt); int n = vsnprintf (dst, size, fmt, ap); va_end (ap); return n;
}

/* ---- The fake document ---- */
#define MAX_ITEMS 8
static struct { vec3_t mins, maxs; } boxes[MAX_ITEMS];
static vec3_t			  points[MAX_ITEMS];
static int				  box_count, point_count;
static editor_selection_t selection;
static qboolean			  sector_document = true, reject_group_move;
static int				  single_moves, single_point_moves, single_removes, single_point_removes, creates, duplicates;
static int				  group_moves, group_removes, merges, lights_created;
static vec3_t			  light_created_at;
static qboolean			  reject_merge;
static vec3_t			  group_delta;
static const char		 *session_status = "Ready";

static int BrushCount (void *ctx) { (void)ctx; return box_count; }
static qboolean Bounds (void *ctx, int index, vec3_t mins, vec3_t maxs)
{
	(void)ctx; if (index < 0 || index >= box_count) return false;
	VectorCopy (boxes[index].mins, mins); VectorCopy (boxes[index].maxs, maxs); return true;
}
static int FaceCount (void *ctx, int index) { (void)ctx; return index >= 0 && index < box_count ? 6 : 0; }
static int FaceVertices (void *ctx, int index, int face, vec3_t *verts, int capacity)
{
	(void)ctx;
	static const int corners[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
	if (index < 0 || index >= box_count || face < 0 || face >= 6 || capacity < 4) return 0;
	for (int k = 0; k < 4; ++k)
		for (int axis = 0; axis < 3; ++axis)
			verts[k][axis] = (corners[face][k] & (1 << axis)) ? boxes[index].maxs[axis] : boxes[index].mins[axis];
	return 4;
}
static int Primary (editor_item_kind_t kind)
{
	editor_item_t item;
	return EditorSelection_Primary (&selection, &item) && item.kind == kind ? item.index : -1;
}
static int Selected (void *ctx) { (void)ctx; return Primary (EDITOR_ITEM_VOLUME); }
static int PointSelected (void *ctx) { (void)ctx; return Primary (EDITOR_ITEM_POINT); }
static void Select (void *ctx, int index)
{
	(void)ctx; EditorSelection_Clear (&selection);
	if (index >= 0) EditorSelection_Add (&selection, (editor_item_t){EDITOR_ITEM_VOLUME, index});
}
static void PointSelect (void *ctx, int index)
{
	(void)ctx; EditorSelection_Clear (&selection);
	if (index >= 0) EditorSelection_Add (&selection, (editor_item_t){EDITOR_ITEM_POINT, index});
}
static int PointCount (void *ctx) { (void)ctx; return point_count; }
static qboolean PointOrigin (void *ctx, int index, vec3_t origin)
{ (void)ctx; if (index < 0 || index >= point_count) return false; VectorCopy (points[index], origin); return true; }
static qboolean PointMove (void *ctx, int index, const vec3_t origin)
{ (void)ctx; assert (index >= 0 && index < point_count); VectorCopy (origin, points[index]); ++single_point_moves; return true; }
static qboolean PointRemove (void *ctx, int index) { (void)ctx; (void)index; ++single_point_removes; return true; }
static qboolean PointCreate (void *ctx, const vec3_t origin) { (void)ctx; VectorCopy (origin, light_created_at); ++lights_created; return true; }
static qboolean SetBounds (void *ctx, int index, const vec3_t mins, const vec3_t maxs)
{
	(void)ctx; assert (index >= 0 && index < box_count);
	VectorCopy (mins, boxes[index].mins); VectorCopy (maxs, boxes[index].maxs); ++single_moves; return true;
}
static qboolean Create (void *ctx, const vec3_t mins, const vec3_t maxs) { (void)ctx; (void)mins; (void)maxs; ++creates; return true; }
static void Remove (void *ctx) { (void)ctx; ++single_removes; }
static qboolean Duplicate (void *ctx) { (void)ctx; ++duplicates; return true; }
/* Undo in the fake brings back a selection of two rooms and a light, as the
 * session does when that was selected before the change being undone. */
static int session_actions;
static void Action (void *ctx, editor_ui_action_t action)
{
	(void)ctx; ++session_actions;
	if (action != EDITOR_UI_UNDO) return;
	const editor_item_t restored[] = {{EDITOR_ITEM_VOLUME, 0}, {EDITOR_ITEM_POINT, 0}, {EDITOR_ITEM_VOLUME, 1}};
	EditorSelection_Set (&selection, restored, 3);
}
static int prop_types[MAX_ITEMS]; /* all rooms, unless a test says otherwise */
static int PropType (void *ctx, int sector) { (void)ctx; return sector >= 0 && sector < box_count ? prop_types[sector] : -1; }
/* A library of seven materials. A thumbnail is "made" the third time it is
 * asked for, to stand for the few a frame that the session makes. */
static editor_materials_t fake_library;
static char				  material_current[EDITOR_MATERIAL_NAME_MAX] = "stone1";
static int				  thumbnail_asks[16], rescans;
static void FillLibrary (qboolean more)
{
	static const char *const files[] = {"textures/stone1.png", "textures/brick_red.png", "textures/walls/plaster.png", "textures/walls/brick_yellow.png",
		"textures/metal_floor.tga", "textures/liquids/#slime.png", "textures/walls/old/a_very_long_material_name_for_a_cell.png", "textures/zz_new.png"};
	EditorMaterials_Free (&fake_library);
	for (int i = 0; i < (more ? 8 : 7); ++i) assert (EditorMaterials_AddImage (&fake_library, files[i]));
	EditorMaterials_Sort (&fake_library);
}
static const editor_materials_t *Materials (void *ctx) { (void)ctx; return &fake_library; }
static void MaterialsRescan (void *ctx) { (void)ctx; ++rescans; FillLibrary (true); memset (thumbnail_asks, 0, sizeof (thumbnail_asks)); }
static void *MaterialThumbnail (void *ctx, size_t index)
{ (void)ctx; assert (index < fake_library.count); return ++thumbnail_asks[index] >= 3 ? (void *)(uintptr_t)(1000 + index) : NULL; }
static const char *MaterialCurrent (void *ctx) { (void)ctx; return material_current; }
static qboolean MaterialSetCurrent (void *ctx, const char *name) { (void)ctx; snprintf (material_current, sizeof (material_current), "%s", name); return true; }
/* Applying: to the selection's volumes, or to one face; and what a face has. */
static int		selection_applies, face_applies, applied_sector, applied_face;
static char		applied_material[EDITOR_MATERIAL_NAME_MAX];
static qboolean reject_apply;
static qboolean SelectionApplyMaterial (void *ctx)
{
	(void)ctx; if (reject_apply) return false;
	++selection_applies; snprintf (applied_material, sizeof (applied_material), "%s", material_current); return true;
}
static qboolean FaceApplyMaterial (void *ctx, int sector, int face)
{
	(void)ctx; if (reject_apply) return false;
	++face_applies; applied_sector = sector; applied_face = face; snprintf (applied_material, sizeof (applied_material), "%s", material_current); return true;
}
static const char *FaceMaterial (void *ctx, int sector, int face)
{ (void)ctx; return sector >= 0 && sector < box_count && face >= 0 && face < 6 ? (sector == 0 ? "walls/plaster" : "metal_floor") : NULL; }
/* A source face and a move, for the Face tool's multi-selection. */
static int face_moves;
static int SourceFaceVertices (void *ctx, int sector, int face, vec3_t *verts, int capacity)
{
	if (sector < 0 || sector >= box_count || face < 0 || face >= 6) return 0;
	if (capacity < 4) return 4;
	assert (verts && FaceVertices (ctx, sector, face, verts, capacity) == 4);
	return 4;
}
static qboolean MoveFace (void *ctx, int sector, int face, const vec3_t delta)
{ (void)ctx; (void)sector; (void)face; (void)delta; ++face_moves; return true; }
/* Pictures for the 3D view: none until they are "loaded". One repeat of the
 * plaster is 128 by 64 units, of the metal 64 by 64. */
static qboolean pictures_ready, metal_missing;
static int		picture_asks;
#define PLASTER_PICTURE ((void *)(uintptr_t)0x100)
#define METAL_PICTURE	((void *)(uintptr_t)0x200)
static void *MaterialPicture (void *ctx, const char *name, int *tile_width, int *tile_height)
{
	(void)ctx; ++picture_asks;
	if (!pictures_ready || !name) return NULL;
	if (!strcmp (name, "walls/plaster")) { *tile_width = 128; *tile_height = 64; return PLASTER_PICTURE; }
	/* A size may be known of a picture that cannot be shown. */
	if (!strcmp (name, "metal_floor")) { *tile_width = 64; *tile_height = 64; return metal_missing ? NULL : METAL_PICTURE; }
	return NULL;
}
/* How each face's material is laid. The document refuses a scale past its
 * limit, with a reason, and anything at all when told to. */
static double	face_alignments[MAX_ITEMS][6][EDITOR_UI_ALIGNMENT_VALUES];
static int		alignment_sets, fits;
static qboolean reject_alignment;
static const char *alignment_refusal = "Material alignment is out of range";
static const char *emission_refusal = "Emission must be a multiplier from 0.00390625 to 256";
static qboolean FaceAlignment (void *ctx, int sector, int face, double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	(void)ctx;
	static const double none[EDITOR_UI_ALIGNMENT_VALUES] = {0, 0, 1, 1, 0, 1}, nonsense[EDITOR_UI_ALIGNMENT_VALUES] = {7, 7, 7, 7, 7, 7};
	/* A face that has none answers no, and what it leaves behind means nothing. */
	memcpy (alignment, nonsense, sizeof (nonsense));
	if (sector < 0 || sector >= box_count || face < 0 || face >= 6 || !memcmp (face_alignments[sector][face], none, sizeof (none))) return false;
	memcpy (alignment, face_alignments[sector][face], sizeof (none));
	return true;
}
static qboolean SetFaceAlignment (void *ctx, int sector, int face, const double alignment[EDITOR_UI_ALIGNMENT_VALUES])
{
	(void)ctx;
	if (reject_alignment) return false;
	if (fabs (alignment[2]) > 256 || fabs (alignment[3]) > 256) { session_status = alignment_refusal; return false; }
	if (!(alignment[5] >= 1.0 / 256 && alignment[5] <= 256)) { session_status = emission_refusal; return false; }
	memcpy (face_alignments[sector][face], alignment, sizeof (face_alignments[0][0])); ++alignment_sets; return true;
}
static qboolean FitFace (void *ctx, int sector, int face)
{
	(void)ctx;
	static const double fitted[5] = {16, 0, 2, 0.5, 0};
	if (reject_alignment) return false;
	/* Fitting lays the material; the face's light stays as it was. */
	memcpy (face_alignments[sector][face], fitted, sizeof (fitted)); ++fits; return true;
}
static qboolean SectorMode (void *ctx) { (void)ctx; return sector_document; }
static const char *SessionStatus (void *ctx) { (void)ctx; return session_status; }
static int SelectionCount (void *ctx) { (void)ctx; return selection.count; }
static qboolean SelectionItem (void *ctx, int position, editor_item_t *item)
{
	(void)ctx; if (position < 0 || position >= selection.count) return false;
	*item = selection.items[position]; return true;
}
static void SelectionSet (void *ctx, const editor_item_t *items, int count)
{
	(void)ctx; EditorSelection_Clear (&selection);
	for (int i = 0; i < count; ++i)
		if (items[i].index >= 0 && items[i].index < (items[i].kind == EDITOR_ITEM_POINT ? point_count : box_count)) EditorSelection_Add (&selection, items[i]);
}
static qboolean SelectionTranslate (void *ctx, const vec3_t delta)
{
	(void)ctx; if (reject_group_move) return false;
	for (int i = 0; i < selection.count; ++i)
	{
		const editor_item_t item = selection.items[i];
		if (item.kind == EDITOR_ITEM_POINT) VectorAdd (points[item.index], delta, points[item.index]);
		else { VectorAdd (boxes[item.index].mins, delta, boxes[item.index].mins); VectorAdd (boxes[item.index].maxs, delta, boxes[item.index].maxs); }
	}
	VectorCopy (delta, group_delta); ++group_moves; return true;
}
static qboolean SelectionRemove (void *ctx) { (void)ctx; ++group_removes; EditorSelection_Clear (&selection); return true; }
static qboolean SelectionMerge (void *ctx) { (void)ctx; if (reject_merge) return false; ++merges; return true; }
static int references;
static qboolean SelectionReference (void *ctx) { (void)ctx; ++references; return true; }

/* ---- Helpers ---- */
static qboolean Has (editor_item_kind_t kind, int index) { return EditorSelection_Contains (&selection, (editor_item_t){kind, index}); }
#define VOLUME EDITOR_ITEM_VOLUME
#define POINT EDITOR_ITEM_POINT
static void Mouse (int x, int y) { mouse_x = x; mouse_y = y; EditorUI_Update (); }
static void Click (int key, qboolean down) { assert (EditorUI_KeyEvent (key, down)); }
static void Key (int key) { Click (key, true); Click (key, false); }
static void Pixel (float h, float v, int *x, int *y)
{
	float sx, sy; EditorUI_WorldToScreen (h, v, &sx, &sy);
	*x = (int)lroundf (sx); *y = (int)lroundf (sy);
}
static void Press (float h, float v) { int x, y; Pixel (h, v, &x, &y); Mouse (x, y); Click (K_MOUSE1, true); }
static void Release (float h, float v) { int x, y; Pixel (h, v, &x, &y); Mouse (x, y); Click (K_MOUSE1, false); }
static void ClickAt (float h, float v) { Press (h, v); Release (h, v); }
static void CtrlClickAt (float h, float v) { Click (K_CTRL, true); ClickAt (h, v); Click (K_CTRL, false); }
/* The shell draws only into a command buffer; any non-null one will do. */
static void Draw (void)
{
	polygon_count = fill_count = text_count = texture_count = world_count = world_begins = world_ends = 0;
	EditorUI_Draw ((cb_context_t *)(uintptr_t)1);
	assert (!world_open);
}
/* As the engine does each frame: update, then draw. */
static void Frame (void) { EditorUI_Update (); Draw (); }
static void ResetCounters (void)
{
	single_moves = single_point_moves = single_removes = single_point_removes = creates = duplicates = group_moves = group_removes = merges = lights_created = 0;
	group_delta[0] = group_delta[1] = group_delta[2] = 0;
}
static qboolean NothingChanged (void)
{ return !single_moves && !single_point_moves && !single_removes && !single_point_removes && !creates && !duplicates && !group_moves && !group_removes && !merges; }
/* How many of the four edges of a rectangle in the top view are drawn in a
 * colour, judged by a segment whose middle is the middle of the edge. */
static int Outline (float h0, float v0, float h1, float v1, int color)
{
	const float middles[4][2] = {{(h0 + h1) * 0.5f, v0}, {(h0 + h1) * 0.5f, v1}, {h0, (v0 + v1) * 0.5f}, {h1, (v0 + v1) * 0.5f}};
	int n = 0;
	for (int edge = 0; edge < 4; ++edge)
	{
		float x, y; qboolean found = false;
		EditorUI_WorldToScreen (middles[edge][0], middles[edge][1], &x, &y);
		for (int i = 0; i < polygon_count && !found; ++i)
			found = polygons[i].color == color && !polygons[i].depth_write && fabsf (polygons[i].x - x) < 2 && fabsf (polygons[i].y - y) < 2;
		n += found;
	}
	return n;
}
static int BoxOutline (int index, float dh, float dv, int color)
{ return Outline (boxes[index].mins[0] + dh, boxes[index].mins[1] + dv, boxes[index].maxs[0] + dh, boxes[index].maxs[1] + dv, color); }
/* The colour of the point marker drawn at a place in the top view, or -1. */
static int Marker (float h, float v)
{
	float x, y; EditorUI_WorldToScreen (h, v, &x, &y);
	for (int i = 0; i < fill_count; ++i)
		if (fills[i].w == 11 && fills[i].h == 11 && fabsf (fills[i].x + 5 - x) < 1 && fabsf (fills[i].y + 5 - y) < 1) return fills[i].color;
	return -1;
}
static qboolean Drew (const char *text)
{
	for (int i = 0; i < text_count; ++i) if (!strcmp (texts[i], text)) return true;
	return false;
}
/* Faces of a selected volume in the 3D view keep their own colours and get
 * a translucent yellow wash over them. */
static qboolean SelectedFace (int i) { return !polygons[i].depth_write && polygons[i].color == 111 && polygons[i].alpha > 0.1f && polygons[i].alpha < 0.6f; }
static int HighlightedFaces (void)
{
	int n = 0;
	for (int i = 0; i < polygon_count; ++i) if (SelectedFace (i)) ++n;
	return n;
}
/* Faces painted flat yellow all over, which is how a selection used to look. */
static int FlatYellowFaces (void)
{
	int n = 0;
	for (int i = 0; i < polygon_count; ++i) if (polygons[i].depth_write && polygons[i].color == 111) ++n;
	return n;
}
/* Lines in the selected colour that cross at a place on screen: the marker
 * of a selected point in the 3D view. */
static int SelectedPointLines (const int at[2])
{
	int n = 0;
	for (int i = 0; i < polygon_count; ++i)
		if (!polygons[i].depth_write && polygons[i].color == 15 && fabsf (polygons[i].x - at[0]) < 2 && fabsf (polygons[i].y - at[1]) < 2) ++n;
	return n;
}
static void SetBox (int index, float x, float y, float z)
{
	boxes[index].mins[0] = x; boxes[index].mins[1] = y; boxes[index].mins[2] = z;
	boxes[index].maxs[0] = x + 64; boxes[index].maxs[1] = y + 64; boxes[index].maxs[2] = z + 64;
}
static void SetPoint (int index, float x, float y, float z) { points[index][0] = x; points[index][1] = y; points[index][2] = z; }
/* Three rooms and two lights, seen from above:
 *   C . . . .
 *   . . . . P1
 *   A . B . P0 */
static void Scene (qboolean with_set)
{
	editor_ui_adapter_t api = {0};
	api.brush_count = BrushCount; api.brush_bounds = Bounds; api.selected = Selected; api.select = Select;
	api.brush_face_count = FaceCount; api.brush_face_vertices = FaceVertices;
	api.create_box = Create; api.set_bounds = SetBounds; api.remove_selected = Remove; api.status = SessionStatus; api.sector_mode = SectorMode;
	api.action = Action; api.sector_prop_type = PropType;
	api.materials = Materials; api.materials_rescan = MaterialsRescan; api.material_thumbnail = MaterialThumbnail;
	api.material_current = MaterialCurrent; api.material_set_current = MaterialSetCurrent;
	api.selection_apply_material = SelectionApplyMaterial; api.sector_apply_material = FaceApplyMaterial; api.sector_face_material = FaceMaterial;
	api.sector_source_face_vertices = SourceFaceVertices; api.sector_move_face = MoveFace;
	api.material_picture = MaterialPicture; pictures_ready = metal_missing = no_projection = false; picture_asks = 0;
	memset (prop_types, 0, sizeof (prop_types));
	api.sector_face_alignment = FaceAlignment; api.sector_set_face_alignment = SetFaceAlignment; api.sector_fit_face = FitFace;
	for (int sector = 0; sector < MAX_ITEMS; ++sector)
		for (int face = 0; face < 6; ++face) { static const double none[EDITOR_UI_ALIGNMENT_VALUES] = {0, 0, 1, 1, 0, 1}; memcpy (face_alignments[sector][face], none, sizeof (none)); }
	alignment_sets = fits = 0; reject_alignment = false;
	selection_applies = face_applies = face_moves = 0; applied_sector = applied_face = -1; applied_material[0] = 0; reject_apply = false;
	FillLibrary (false); memset (thumbnail_asks, 0, sizeof (thumbnail_asks)); rescans = 0; snprintf (material_current, sizeof (material_current), "stone1");
	api.point_count = PointCount; api.point_origin = PointOrigin; api.point_selected = PointSelected; api.point_select = PointSelect;
	api.point_set_origin = PointMove; api.point_remove = PointRemove; api.duplicate_selected = Duplicate; api.point_create_light = PointCreate;
	if (with_set)
	{
		api.selection_count = SelectionCount; api.selection_item = SelectionItem; api.selection_set = SelectionSet;
		api.selection_translate = SelectionTranslate; api.selection_remove = SelectionRemove; api.selection_merge = SelectionMerge;
	}
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api);
	box_count = 3; SetBox (0, 0, 0, 0); SetBox (1, 128, 0, 0); SetBox (2, 0, 128, 0);
	point_count = 2; SetPoint (0, 288, 16, 32); SetPoint (1, 288, 96, 32);
	EditorSelection_Clear (&selection); sector_document = true; reject_group_move = reject_merge = false; session_status = "Ready";
	const vec3_t origin = {144, 96, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true);
	Mouse (640, 360); ResetCounters ();
}

static void TestBuildingASelection (void)
{
	Scene (true);
	ClickAt (32, 32); assert (selection.count == 1 && Selected (NULL) == 0);
	/* Ctrl adds, makes the new item the primary one, and starts no drag. */
	Click (K_CTRL, true); Press (160, 32); Release (192, 64); Click (K_CTRL, false);
	assert (selection.count == 2 && Has (VOLUME, 0) && Selected (NULL) == 1 && NothingChanged ());
	/* Volumes and points share the selection. */
	CtrlClickAt (288, 16);
	assert (selection.count == 3 && Has (VOLUME, 0) && Has (VOLUME, 1) && PointSelected (NULL) == 0 && Selected (NULL) == -1);
	/* Ctrl on a selected item takes it out. */
	CtrlClickAt (32, 32); assert (selection.count == 2 && !Has (VOLUME, 0) && Has (VOLUME, 1) && Has (POINT, 0));
	/* Ctrl on empty space keeps the selection and creates nothing. */
	Click (K_CTRL, true); Press (96, 96); Release (160, 160); Click (K_CTRL, false);
	assert (selection.count == 2 && NothingChanged ());
	/* A plain click on another item replaces the selection. */
	ClickAt (32, 160); assert (selection.count == 1 && Selected (NULL) == 2);
	/* So does a plain click on a member, once released without moving. */
	CtrlClickAt (160, 32); CtrlClickAt (288, 96); assert (selection.count == 3);
	Press (32, 160); assert (selection.count == 3 && Selected (NULL) == 2); /* kept for a possible drag */
	Release (32, 160); assert (selection.count == 1 && Selected (NULL) == 2 && NothingChanged ());
	CtrlClickAt (160, 32); CtrlClickAt (288, 96);
	Press (288, 96); assert (selection.count == 3);
	Release (288, 96); assert (selection.count == 1 && PointSelected (NULL) == 1 && NothingChanged ());
}

static void TestGroupDrag (void)
{
	Scene (true);
	ClickAt (32, 32); CtrlClickAt (288, 16); CtrlClickAt (160, 32); /* A, P0, then B as primary */
	ResetCounters ();
	Press (180, 12); Mouse (mouse_x + 32, mouse_y - 48); Draw (); /* on B, clear of the move gizmo's arrows */
	/* Everything selected is previewed at the new place, in the selected
	 * colour; the rest stays where it is. */
	assert (BoxOutline (0, 32, 48, 111) == 4 && BoxOutline (1, 32, 48, 111) == 4 && Marker (288 + 32, 16 + 48) == 15);
	assert (BoxOutline (2, 0, 0, 152) == 4 && !BoxOutline (2, 32, 48, 111) && Marker (288, 96) == 111 && Marker (288 + 32, 96 + 48) == -1);
	assert (Marker (288, 16) == -1);
	Click (K_MOUSE1, false);
	/* One step moves the whole selection; nothing is moved item by item. */
	assert (group_moves == 1 && group_delta[0] == 32 && group_delta[1] == 48 && group_delta[2] == 0 && !single_moves && !single_point_moves);
	assert (boxes[0].mins[0] == 32 && boxes[0].mins[1] == 48 && boxes[1].mins[0] == 160 && points[0][0] == 320 && points[0][1] == 64);
	assert (boxes[2].mins[0] == 0 && points[1][0] == 288);
	assert (selection.count == 3 && Selected (NULL) == 1);
	/* After the drag the preview is gone. */
	Draw (); assert (BoxOutline (0, 0, 0, 111) == 4 && BoxOutline (1, 0, 0, 111) == 4 && !BoxOutline (1, 32, 48, 111));

	/* Grabbing a selected point drags the group too. */
	ResetCounters ();
	Press (320, 64); assert (selection.count == 3 && PointSelected (NULL) == 0);
	Mouse (mouse_x - 16, mouse_y); Draw ();
	assert (Marker (320 - 16, 64) == 15 && BoxOutline (0, -16, 0, 111) == 4 && BoxOutline (1, -16, 0, 111) == 4);
	Click (K_MOUSE1, false);
	assert (group_moves == 1 && group_delta[0] == -16 && group_delta[1] == 0 && !single_moves && !single_point_moves);
	assert (boxes[0].mins[0] == 16 && points[0][0] == 304 && selection.count == 3);

	/* A move the document refuses changes nothing and says so. */
	ResetCounters (); reject_group_move = true;
	Press (304, 64); Mouse (mouse_x + 32, mouse_y); Click (K_MOUSE1, false);
	assert (!group_moves && !single_moves && !single_point_moves && points[0][0] == 304 && selection.count == 3);
	assert (strstr (EditorUI_GetStatus (), "Move rejected"));
	reject_group_move = false;

	/* An item outside the selection is dragged alone, as before. */
	ResetCounters ();
	Press (32, 160); Mouse (mouse_x + 16, mouse_y); Click (K_MOUSE1, false);
	assert (selection.count == 1 && Selected (NULL) == 2 && single_moves == 1 && !group_moves && boxes[2].mins[0] == 16);
	/* A volume selected alone still resizes by its corner handle; among
	 * several the same press moves the group instead. */
	ResetCounters ();
	Press (boxes[2].maxs[0] - 2, boxes[2].mins[1] + 2); Mouse (mouse_x + 16, mouse_y); Click (K_MOUSE1, false);
	assert (single_moves == 1 && boxes[2].mins[0] == 16 && boxes[2].maxs[0] == 96);
	ClickAt (48, 80); CtrlClickAt (48, 160); assert (selection.count == 2 && Selected (NULL) == 2); ResetCounters ();
	Press (boxes[2].maxs[0] - 2, boxes[2].mins[1] + 2); Mouse (mouse_x + 16, mouse_y); Click (K_MOUSE1, false);
	assert (group_moves == 1 && !single_moves && boxes[2].mins[0] == 32 && boxes[2].maxs[0] == 112);
}

static void TestCommands (void)
{
	Scene (true);
	const editor_action_t *all = EditorActions_Find ("edit.select_all"), *none = EditorActions_Find ("edit.select_none");
	assert (all && none && EditorActions_Enabled (all) && !EditorActions_Enabled (none));
	/* Select All takes every volume and point and keeps the primary item. */
	ClickAt (160, 32);
	Click (K_CTRL, true); Key ('a'); Click (K_CTRL, false);
	assert (selection.count == 5 && Selected (NULL) == 1 && Has (VOLUME, 0) && Has (VOLUME, 2) && Has (POINT, 0) && Has (POINT, 1));
	assert (!strcmp (EditorUI_GetStatus (), "Selected 5 items") && EditorActions_Enabled (none));
	char info[256]; EditorUI_GetInfo (info, sizeof (info)); assert (strstr (info, "  5 ITEMS"));
	/* The inspector names the count, and follows it. */
	Frame (); assert (Drew ("5 items selected"));
	CtrlClickAt (32, 32); Frame (); assert (Drew ("4 items selected") && !Drew ("5 items selected"));

	/* Moving along the view axis moves the group in one step. */
	ResetCounters (); Key (K_PGUP);
	assert (group_moves == 1 && group_delta[0] == 0 && group_delta[1] == 0 && group_delta[2] == 16 && !single_moves && !single_point_moves);
	Key (K_PGDN); assert (group_moves == 2 && group_delta[2] == -16);
	/* Extending is for one volume. */
	ResetCounters (); Click (K_SHIFT, true); Key (K_PGUP); Click (K_SHIFT, false);
	assert (NothingChanged () && strstr (EditorUI_GetStatus (), "one volume at a time"));
	/* Duplicate is the session's to carry out for the whole set. */
	Click (K_CTRL, true); Key ('d'); Click (K_CTRL, false); assert (duplicates == 1);
	/* Delete removes the set in one step. */
	ResetCounters (); Key (K_DEL);
	assert (group_removes == 1 && !single_removes && !single_point_removes && selection.count == 0);
	Frame (); assert (Drew ("Nothing selected"));

	/* With one item selected the single-item paths are unchanged. */
	ClickAt (160, 32); ResetCounters (); Key (K_DEL); assert (single_removes == 1 && !group_removes);
	ClickAt (288, 16); ResetCounters (); Key (K_DEL); assert (single_point_removes == 1 && !group_removes);
	ResetCounters (); Key (K_PGUP); assert (single_point_moves == 1 && !group_moves);

	/* Select None, by key. */
	CtrlClickAt (160, 32); assert (selection.count == 2);
	Click (K_CTRL, true); Click (K_SHIFT, true); Key ('a'); Click (K_SHIFT, false); Click (K_CTRL, false);
	assert (selection.count == 0 && !EditorActions_Enabled (none));

	/* The vertex tool works on one sector: it keeps the primary item only,
	 * and there is no Select All while it is active. */
	ClickAt (32, 32); CtrlClickAt (160, 32); CtrlClickAt (32, 160); assert (selection.count == 3);
	Key ('v'); assert (selection.count == 1 && Selected (NULL) == 2 && !EditorActions_Enabled (all));
	Click (K_CTRL, true); assert (!EditorUI_KeyEvent ('a', true) || selection.count == 1); EditorUI_KeyEvent ('a', false); Click (K_CTRL, false);
	assert (selection.count == 1);
	Key ('v'); assert (EditorActions_Enabled (all));

	/* Legacy brush documents have no Select All. */
	sector_document = false; assert (!EditorActions_Enabled (all)); sector_document = true;
}

static void TestHighlight (void)
{
	Scene (true);
	ClickAt (32, 32); CtrlClickAt (288, 16); Draw ();
	assert (BoxOutline (0, 0, 0, 111) == 4 && !BoxOutline (0, 0, 0, 152) && BoxOutline (1, 0, 0, 152) == 4 && !BoxOutline (1, 0, 0, 111));
	assert (Marker (288, 16) == 15 && Marker (288, 96) == 111);
	CtrlClickAt (160, 32); Draw ();
	assert (BoxOutline (0, 0, 0, 111) == 4 && BoxOutline (1, 0, 0, 111) == 4 && BoxOutline (2, 0, 0, 152) == 4 && !BoxOutline (2, 0, 0, 111));
	/* The selection can change without the viewport's doing: the draw
	 * shows what is selected at the time. */
	Select (NULL, 2); Draw ();
	assert (BoxOutline (2, 0, 0, 111) == 4 && !BoxOutline (0, 0, 0, 111) && !BoxOutline (1, 0, 0, 111) && Marker (288, 16) == 111);
}

/* The 3D view: find where each box is on screen from the faces it draws
 * when selected alone, then build a selection by clicking there. */
static void TestPerspective (void)
{
	Scene (true);
	SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 360);
	int at[2][2], faces[2];
	for (int i = 0; i < 2; ++i)
	{
		Select (NULL, i); Draw (); faces[i] = HighlightedFaces (); assert (faces[i] > 0 && !FlatYellowFaces ());
		for (int p = 0; p < polygon_count; ++p)
			if (SelectedFace (p)) { at[i][0] = (int)polygons[p].x; at[i][1] = (int)polygons[p].y; break; }
	}
	Select (NULL, -1); Draw (); assert (!HighlightedFaces ());
	Mouse (at[0][0], at[0][1]); Key (K_MOUSE1); assert (selection.count == 1 && Selected (NULL) == 0);
	Click (K_CTRL, true); Mouse (at[1][0], at[1][1]); Key (K_MOUSE1); Click (K_CTRL, false);
	assert (selection.count == 2 && Selected (NULL) == 1 && NothingChanged ());
	Draw (); assert (HighlightedFaces () == faces[0] + faces[1]);
	/* Ctrl on the sky keeps the selection. */
	Click (K_CTRL, true); Mouse (640, 40); Key (K_MOUSE1); Click (K_CTRL, false); assert (selection.count == 2 && NothingChanged ());
	/* Dragging one member moves both. */
	Mouse (at[0][0], at[0][1]); Click (K_MOUSE1, true); assert (selection.count == 2 && Selected (NULL) == 0);
	Mouse (at[0][0] + 150, at[0][1]); Click (K_MOUSE1, false);
	assert (group_moves == 1 && !single_moves && (group_delta[0] || group_delta[1] || group_delta[2]));
	assert (boxes[1].mins[1] == 96 + group_delta[1] && selection.count == 2);
	/* Ctrl again takes one out; a plain click replaces the selection. */
	Select (NULL, 0); SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); ResetCounters ();
	Click (K_CTRL, true); Mouse (at[1][0], at[1][1]); Key (K_MOUSE1); Mouse (at[0][0], at[0][1]); Key (K_MOUSE1); Click (K_CTRL, false);
	assert (selection.count == 1 && Selected (NULL) == 1);
	Click (K_CTRL, true); Mouse (at[0][0], at[0][1]); Key (K_MOUSE1); Click (K_CTRL, false); assert (selection.count == 2);
	Mouse (at[1][0], at[1][1]); Key (K_MOUSE1); assert (selection.count == 1 && Selected (NULL) == 1 && NothingChanged ());

	/* Points join in. Find the light the same way, from its marker. */
	int light[2] = {-1, -1};
	point_count = 1; SetPoint (0, 200, 0, 48); PointSelect (NULL, 0); Draw ();
	for (int p = 0; p < polygon_count && light[0] < 0; ++p)
		if (!polygons[p].depth_write && polygons[p].color == 15) { light[0] = (int)lroundf (polygons[p].x); light[1] = (int)lroundf (polygons[p].y); }
	assert (SelectedPointLines (light) == 2);
	Select (NULL, 0); Draw (); assert (!SelectedPointLines (light) && HighlightedFaces () == faces[0]);
	Click (K_CTRL, true); Mouse (light[0], light[1]); Key (K_MOUSE1); Click (K_CTRL, false);
	assert (selection.count == 2 && PointSelected (NULL) == 0 && Has (VOLUME, 0) && NothingChanged ());
	Draw (); assert (SelectedPointLines (light) == 2 && HighlightedFaces () == faces[0]);
	/* It stays marked when something else becomes the primary item. */
	Click (K_CTRL, true); Mouse (at[1][0], at[1][1]); Key (K_MOUSE1); Click (K_CTRL, false); assert (selection.count == 3 && Selected (NULL) == 1);
	Draw (); assert (SelectedPointLines (light) == 2 && HighlightedFaces () == faces[0] + faces[1]);
	Click (K_CTRL, true); Key (K_MOUSE1); Click (K_CTRL, false); assert (selection.count == 2 && PointSelected (NULL) == 0);
	Mouse (light[0], light[1]);
	Click (K_MOUSE1, true); assert (selection.count == 2);
	Mouse (light[0] + 150, light[1]); Click (K_MOUSE1, false);
	assert (group_moves == 1 && !single_point_moves && !single_moves && (group_delta[0] || group_delta[1] || group_delta[2]));
	assert (points[0][1] == group_delta[1] && boxes[0].mins[1] == -160 + group_delta[1] && boxes[1].mins[1] == 96);
	Click (K_CTRL, true); Mouse (light[0], light[1] - 200); Key (K_MOUSE1); Click (K_CTRL, false); assert (selection.count == 2);
}

/* The selection box as drawn: its translucent body, and whether its top edge
 * is one solid line. Corners are in world units of the top view. */
static qboolean BoxBody (float h0, float v0, float h1, float v1, qboolean *solid)
{
	float left, top, right, bottom; qboolean body = false;
	EditorUI_WorldToScreen (fminf (h0, h1), fmaxf (v0, v1), &left, &top); EditorUI_WorldToScreen (fmaxf (h0, h1), fminf (v0, v1), &right, &bottom);
	*solid = false;
	for (int i = 0; i < fill_count; ++i)
	{
		if (fills[i].color != 15 || fabsf (fills[i].x - left) > 1 || fabsf (fills[i].y - top) > 1 || fabsf (fills[i].w - (right - left)) > 1) continue;
		if (fabsf (fills[i].h - (bottom - top)) <= 1) body = true;
		if (fills[i].h == 1) *solid = true;
	}
	return body;
}
/* Dragging from empty space in a 2D view draws a selection box. */
static void TestSelectionBox (void)
{
	char info[256]; qboolean solid;
	Scene (true);
	/* Dragged rightward it takes what it encloses: A and B, not C or the lights. */
	Press (-16, -16); assert (selection.count == 0);
	{ int x, y; Pixel (208, 80, &x, &y); Mouse (x, y); }
	Draw ();
	assert (BoxBody (-16, -16, 208, 80, &solid) && solid);
	/* While it is dragged, what it would select is shown as selected, and
	 * nothing is selected yet. */
	assert (BoxOutline (0, 0, 0, 111) == 4 && BoxOutline (1, 0, 0, 111) == 4 && BoxOutline (2, 0, 0, 152) == 4 && Marker (288, 16) == 111);
	assert (selection.count == 0);
	EditorUI_GetInfo (info, sizeof (info)); assert (strstr (info, "BOX ENCLOSES"));
	Click (K_MOUSE1, false);
	assert (selection.count == 2 && Has (VOLUME, 0) && Has (VOLUME, 1) && NothingChanged () && !strcmp (EditorUI_GetStatus (), "Selected 2 items"));
	Draw (); assert (!BoxBody (-16, -16, 208, 80, &solid));
	EditorUI_GetInfo (info, sizeof (info)); assert (!strstr (info, "BOX ") && strstr (info, "2 ITEMS"));
	/* A box that only reaches part of B leaves it out... */
	Press (-16, -16); Release (150, 80); assert (selection.count == 1 && Selected (NULL) == 0);
	/* ...unless it is dragged leftward, when touching is enough. Its outline is dashed. */
	Press (150, 80);
	{ int x, y; Pixel (-16, -16, &x, &y); Mouse (x, y); }
	Draw (); assert (BoxBody (150, 80, -16, -16, &solid) && !solid && BoxOutline (1, 0, 0, 111) == 4);
	EditorUI_GetInfo (info, sizeof (info)); assert (strstr (info, "BOX TOUCHES"));
	Click (K_MOUSE1, false); assert (selection.count == 2 && Has (VOLUME, 0) && Has (VOLUME, 1));
	/* Touching means overlapping, not sharing an edge: this box ends where B begins. */
	Press (128, 80); Release (100, -16); assert (selection.count == 0);
	/* Lights are taken by their position. */
	Press (270, 0); Release (300, 110); assert (selection.count == 2 && Has (POINT, 0) && Has (POINT, 1));
	Press (300, 110); Release (270, 60); assert (selection.count == 1 && PointSelected (NULL) == 1);
	/* With Ctrl the box adds to the selection, whenever Ctrl is released. */
	Click (K_CTRL, true); Press (-16, 112); Click (K_CTRL, false); Release (80, 208);
	assert (selection.count == 2 && Has (POINT, 1) && Selected (NULL) == 2);
	/* While adding, the preview keeps what is already selected. */
	Click (K_CTRL, true); Press (-16, -16);
	{ int x, y; Pixel (80, 80, &x, &y); Mouse (x, y); }
	Draw (); assert (BoxOutline (0, 0, 0, 111) == 4 && BoxOutline (2, 0, 0, 111) == 4 && Marker (288, 96) == 15 && selection.count == 2);
	Click (K_MOUSE1, false); Click (K_CTRL, false); assert (selection.count == 3 && Selected (NULL) == 0);
	/* A box over nothing, or a click on nothing, clears the selection; with
	 * Ctrl they leave it alone. Nothing is ever created. */
	Click (K_CTRL, true); Press (80, 80); Release (120, 120); ClickAt (100, 100); Click (K_CTRL, false); assert (selection.count == 3);
	Press (80, 80); Release (120, 120); assert (selection.count == 0);
	ClickAt (32, 32); ClickAt (100, 100); assert (selection.count == 0 && NothingChanged ());
	/* A click that wobbles a few pixels is still a click: this one is just
	 * outside A and slides leftward over its edge. */
	ClickAt (160, 32); Press (66, 32); Mouse (mouse_x - 3, mouse_y); Click (K_MOUSE1, false); assert (selection.count == 0);
	/* Escape gives the box up: nothing is selected by it, and the release
	 * that follows is no longer part of anything. A second Escape has
	 * nothing left to cancel. */
	ClickAt (32, 32); Press (-16, -16);
	{ int x, y; Pixel (208, 208, &x, &y); Mouse (x, y); }
	assert (EditorUI_CancelGesture () && !strcmp (EditorUI_GetStatus (), "Drag cancelled") && !EditorUI_CancelGesture ());
	Draw (); assert (!BoxBody (-16, -16, 208, 208, &solid));
	Click (K_MOUSE1, false); assert (selection.count == 1 && Selected (NULL) == 0);
	/* So it does for a move, whether of one item, of a group or by an arrow. */
	ResetCounters (); Press (40, 8); Mouse (mouse_x + 48, mouse_y); assert (EditorUI_CancelGesture ()); Click (K_MOUSE1, false);
	assert (NothingChanged () && boxes[0].mins[0] == 0);
	Draw (); assert (BoxOutline (0, 0, 0, 111) == 4);
	/* Panning is not cancelled. */
	Click (K_MOUSE2, true); Mouse (mouse_x + 20, mouse_y); assert (!EditorUI_CancelGesture ()); Click (K_MOUSE2, false);
	Select (NULL, -1);
	/* A drag that is given up selects nothing. */
	ClickAt (32, 32); Press (-16, -16);
	{ int x, y; Pixel (208, 208, &x, &y); Mouse (x, y); }
	EditorUI_CancelDrag (); Click (K_MOUSE1, false); assert (selection.count == 1 && Selected (NULL) == 0);
	Draw (); assert (!BoxBody (-16, -16, 208, 208, &solid));
	/* Depth along the view axis does not matter: from the front, A and C
	 * stand in the same place. */
	EditorUI_SetView (EDITOR_VIEW_FRONT); Mouse (640, 360);
	Press (-16, -16); Release (80, 80); assert (selection.count == 2 && Has (VOLUME, 0) && Has (VOLUME, 2));
	EditorUI_SetView (EDITOR_VIEW_TOP); Mouse (640, 360);
	/* Shift still draws a new volume from anywhere. */
	ResetCounters (); Click (K_SHIFT, true); Press (80, 80); Release (120, 120); Click (K_SHIFT, false); assert (creates == 1);
	/* The vertex tool has no selection box. */
	ClickAt (32, 32); Key ('v'); ResetCounters ();
	Press (-16, 112);
	{ int x, y; Pixel (80, 208, &x, &y); Mouse (x, y); }
	Draw (); assert (!BoxBody (-16, 112, 80, 208, &solid));
	EditorUI_CancelDrag (); Click (K_MOUSE1, false); Key ('v');
	/* A document with one selected item at a time keeps the old drag, which
	 * creates; so does a legacy brush map. */
	Scene (false); Press (80, 80); Release (120, 120); assert (creates == 1);
	Scene (true); sector_document = false; Press (80, 80); Release (120, 120); assert (creates == 1); sector_document = true;
}

/* The Box tool creates wherever it is dragged, and selects nothing. */
static void TestBoxTool (void)
{
	Scene (true);
	const editor_action_t *box = EditorActions_Find ("tool.box"), *select = EditorActions_Find ("tool.select");
	assert (box && select && EditorActions_Enabled (box) && !EditorActions_Checked (box) && EditorActions_Checked (select));
	Key ('b'); assert (EditorActions_Checked (box) && !EditorActions_Checked (select) && strstr (EditorUI_GetStatus (), "Box tool"));
	/* Over a room, over a light and over empty space alike. */
	ClickAt (32, 32); ClickAt (288, 16); assert (selection.count == 0 && NothingChanged ());
	Press (16, 16); Release (48, 48); assert (creates == 1 && !single_moves && selection.count == 0);
	Press (272, 0); Release (304, 32); assert (creates == 2 && !single_point_moves);
	Press (80, 80); Release (120, 120); assert (creates == 3 && selection.count == 0);
	/* The tool stays on until another is chosen; its key turns it off again. */
	assert (EditorActions_Checked (box));
	Key ('b'); assert (!EditorActions_Checked (box) && EditorActions_Checked (select));
	ResetCounters (); ClickAt (32, 32); assert (selection.count == 1 && !creates);
	Key ('b'); Key ('v'); assert (!EditorActions_Checked (box) && !EditorActions_Checked (select));
	Key ('v'); assert (!EditorActions_Checked (box) && EditorActions_Checked (select)); /* leaving a tool does not bring Box back */
	Key ('b'); assert (EditorActions_Run (select) && EditorActions_Checked (select) && !EditorActions_Checked (box));
	/* Not switched in the middle of a drag. */
	Press (32, 32); Mouse (mouse_x + 16, mouse_y); Key ('b'); assert (!EditorActions_Checked (box)); Click (K_MOUSE1, false);
	/* In the 3D view it draws on the ground, through whatever is in front. */
	SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 360);
	int at[2] = {-1, -1};
	Select (NULL, 0); Draw ();
	for (int p = 0; p < polygon_count && at[0] < 0; ++p)
		if (SelectedFace (p)) { at[0] = (int)polygons[p].x; at[1] = (int)polygons[p].y; }
	assert (at[0] >= 0); Select (NULL, -1); ResetCounters ();
	Mouse (at[0], at[1]); Key (K_MOUSE1); assert (selection.count == 1); /* the Select tool picks the room there */
	Select (NULL, -1); Key ('b'); assert (EditorActions_Checked (box));
	Mouse (at[0], at[1]); Key (K_MOUSE1); assert (selection.count == 0);
	/* Nor does it pick up a light: this one is straight ahead. */
	point_count = 1; SetPoint (0, 200, 0, 48); int light[2] = {-1, -1};
	PointSelect (NULL, 0); Draw ();
	for (int p = 0; p < polygon_count && light[0] < 0; ++p)
		if (!polygons[p].depth_write && polygons[p].color == 15) { light[0] = (int)lroundf (polygons[p].x); light[1] = (int)lroundf (polygons[p].y); }
	assert (light[0] >= 0); Select (NULL, -1);
	Mouse (light[0], light[1]); Key (K_MOUSE1); assert (selection.count == 0);
	Key ('b'); Key (K_MOUSE1); assert (selection.count == 1 && PointSelected (NULL) == 0); Select (NULL, -1); Key ('b');
	/* Choosing another tool here leaves it, and leaving that tool does not bring it back. */
	Key ('f'); assert (!EditorActions_Checked (box)); Key ('f'); assert (!EditorActions_Checked (box) && EditorActions_Checked (select));
	Key ('b'); ResetCounters ();
	Mouse (500, 560); Click (K_MOUSE1, true); Mouse (760, 660); Click (K_MOUSE1, false); assert (creates == 1 && selection.count == 0);
	/* Sector documents only. */
	sector_document = false; assert (!EditorActions_Enabled (box) && !EditorActions_Checked (box)); sector_document = true;
	/* A newly opened document starts with the Select tool. */
	assert (EditorActions_Checked (box)); EditorUI_Focus (origin); assert (!EditorActions_Checked (box) && EditorActions_Checked (select));
}

/* Lines in a colour that mark something in the 3D view, not faces. */
static int Lines3D (int color)
{
	int n = 0;
	for (int i = 0; i < polygon_count; ++i) if (!polygons[i].depth_write && polygons[i].color == color) ++n;
	return n;
}
#define HOVER 244
/* The Select tool outlines what a click would pick. */
static void TestHover (void)
{
	int x, y;
	Scene (true);
	Pixel (32, 32, &x, &y); Mouse (x, y); Draw ();
	assert (BoxOutline (0, 0, 0, HOVER) == 4 && !BoxOutline (0, 0, 0, 152) && BoxOutline (1, 0, 0, 152) == 4 && !BoxOutline (1, 0, 0, HOVER));
	Pixel (100, 100, &x, &y); Mouse (x, y); Draw (); assert (BoxOutline (0, 0, 0, 152) == 4 && !BoxOutline (0, 0, 0, HOVER));
	/* A light is picked before the room behind it. */
	SetPoint (1, 160, 32, 32); Pixel (160, 32, &x, &y); Mouse (x, y); Draw ();
	assert (Marker (160, 32) == HOVER && Marker (288, 16) == 111 && !BoxOutline (1, 0, 0, HOVER));
	Pixel (180, 32, &x, &y); Mouse (x, y); Draw (); assert (Marker (160, 32) == 111 && BoxOutline (1, 0, 0, HOVER) == 4);
	/* What is selected already looks selected. */
	ClickAt (180, 32); Draw (); assert (BoxOutline (1, 0, 0, 111) == 4 && !BoxOutline (1, 0, 0, HOVER));
	ClickAt (160, 32); Draw (); assert (Marker (160, 32) == 15);
	/* Nothing is outlined during a drag, with a menu open, with the Box tool
	 * or the vertex tool, or in a legacy brush map. */
	Press (32, 32); Pixel (180, 40, &x, &y); Mouse (x, y); Draw (); assert (!BoxOutline (1, 0, 0, HOVER) && BoxOutline (1, 0, 0, 152) == 4);
	EditorUI_CancelDrag (); Click (K_MOUSE1, false);
	Pixel (180, 32, &x, &y); Mouse (x, y); Draw (); assert (BoxOutline (1, 0, 0, HOVER) == 4);
	assert (EditorControls_OpenMenu ("Edit")); Draw (); assert (!BoxOutline (1, 0, 0, HOVER));
	EditorControls_OpenMenu (NULL); Draw (); assert (BoxOutline (1, 0, 0, HOVER) == 4);
	Key ('b'); Draw (); assert (!BoxOutline (1, 0, 0, HOVER)); Key ('b');
	Key ('v'); Draw (); assert (!BoxOutline (1, 0, 0, HOVER)); Key ('v');
	Draw (); assert (BoxOutline (1, 0, 0, HOVER) == 4);
	Select (NULL, -1); Pixel (160, 32, &x, &y); Mouse (x, y); Draw (); assert (Marker (160, 32) == HOVER);
	sector_document = false; Draw (); assert (Marker (160, 32) == 111); sector_document = true;
	/* In the 3D view the hovered room's edges are drawn in the same colour. */
	SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 40);
	Select (NULL, 0); Draw (); int at[2] = {-1, -1}; assert (!Lines3D (HOVER));
	for (int p = 0; p < polygon_count && at[0] < 0; ++p) if (SelectedFace (p)) { at[0] = (int)polygons[p].x; at[1] = (int)polygons[p].y; }
	assert (at[0] >= 0);
	Mouse (at[0], at[1]); Draw (); assert (!Lines3D (HOVER)); /* selected */
	Select (NULL, -1); Draw (); assert (Lines3D (HOVER) >= 4 && !HighlightedFaces ());
	Mouse (640, 40); Draw (); assert (!Lines3D (HOVER));
	point_count = 1; SetPoint (0, 200, 0, 48); Mouse (640, 40); PointSelect (NULL, 0); Draw (); int light[2] = {-1, -1};
	for (int p = 0; p < polygon_count && light[0] < 0; ++p)
		if (!polygons[p].depth_write && polygons[p].color == 15) { light[0] = (int)lroundf (polygons[p].x); light[1] = (int)lroundf (polygons[p].y); }
	Select (NULL, -1); Mouse (light[0], light[1]); Draw (); assert (Lines3D (HOVER) == 2);
}

/* Escape, as the engine delivers it: pressed and released. */
static qboolean Escape (void) { const qboolean cancelled = EditorControls_Cancel (); EditorControls_EscapeReleased (); return cancelled; }
/* Where a string was drawn, for clicking a menu item. */
static qboolean TextAt (const char *text, int *x, int *y)
{
	for (int i = 0; i < text_count; ++i) if (!strcmp (texts[i], text)) { *x = (int)text_at[i][0] + 3; *y = (int)text_at[i][1] + 3; return true; }
	return false;
}
static void RightClick (float h, float v)
{
	int x, y; Pixel (h, v, &x, &y); Mouse (x, y); Click (K_MOUSE2, true); Click (K_MOUSE2, false);
}
static void Choose (const char *item)
{
	int x, y; Draw (); assert (TextAt (item, &x, &y));
	Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false); assert (!EditorControls_BlocksEditor ());
}
/* A right click in the scene opens a menu of what can be done there. */
static void TestContextMenu (void)
{
	int x, y;
	Scene (true);
	/* On a room: it becomes the selection, and the menu has its commands. */
	RightClick (32, 32); assert (EditorControls_BlocksEditor () && selection.count == 1 && Selected (NULL) == 0);
	Draw ();
	assert (Drew ("Duplicate") && Drew ("Delete") && Drew ("Cycle Sector Type") && Drew ("Add Light Here") && Drew ("Put Player Start Here"));
	assert (Drew ("Select All") && Drew ("Select None") && !Drew ("Merge Rooms") && Drew ("Ctrl+D"));
	/* A press on the scene closes it without reaching the scene. */
	ResetCounters (); ClickAt (-100, 250); assert (!EditorControls_BlocksEditor () && Selected (NULL) == 0 && NothingChanged ());
	/* A command acts where the menu was opened, not where the item is. */
	RightClick (36, 28); Choose ("Add Light Here");
	assert (lights_created == 1 && light_created_at[0] == 32 && light_created_at[1] == 32);
	RightClick (40, 24); Choose ("Delete"); assert (single_removes == 1);
	/* Two rooms: a right click on one of them keeps both, and they can be merged. */
	ClickAt (32, 32); CtrlClickAt (160, 32); ResetCounters ();
	RightClick (32, 32); assert (selection.count == 2); Draw (); assert (Drew ("Merge Rooms"));
	Choose ("Merge Rooms"); assert (merges == 1);
	/* On something else, that becomes the selection. */
	RightClick (288, 16); assert (selection.count == 1 && PointSelected (NULL) == 0); Draw (); assert (!Drew ("Cycle Sector Type") && Drew ("Delete"));
	assert (Escape () && !EditorControls_BlocksEditor ()); /* Escape, as the engine delivers it */
	/* On empty space the selection stays; with nothing selected, only what
	 * can be added and Select All are offered. */
	RightClick (100, 100); assert (selection.count == 1); Draw (); assert (Drew ("Delete")); Escape ();
	Select (NULL, -1); RightClick (100, 100); Draw ();
	assert (EditorControls_BlocksEditor () && Drew ("Add Light Here") && Drew ("Select All") && !Drew ("Delete") && !Drew ("Duplicate") && !Drew ("Select None"));
	Choose ("Select All"); assert (selection.count == 5);
	/* Dragging with the right button pans as it always did; the middle button never opens the menu. */
	Select (NULL, -1); float before[2], after[2]; EditorUI_ScreenToWorld (640, 360, &before[0], &before[1]);
	Pixel (32, 32, &x, &y); Mouse (x, y); Click (K_MOUSE2, true); Mouse (x + 40, y); Click (K_MOUSE2, false);
	EditorUI_ScreenToWorld (640, 360, &after[0], &after[1]);
	assert (!EditorControls_BlocksEditor () && selection.count == 0 && after[0] == before[0] - 40);
	Pixel (32, 32, &x, &y); Mouse (x, y); Click (K_MOUSE3, true); Click (K_MOUSE3, false); assert (!EditorControls_BlocksEditor () && selection.count == 0);
	/* The tools that do not select leave the selection alone. */
	ClickAt (160, 32); Key ('b'); RightClick (32, 32); assert (EditorControls_BlocksEditor () && Selected (NULL) == 1); Escape (); Key ('b');
	/* The 3D view: the same, by what is under the pointer there. */
	SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 40);
	Select (NULL, 0); Draw (); int at[2] = {-1, -1};
	for (int p = 0; p < polygon_count && at[0] < 0; ++p) if (SelectedFace (p)) { at[0] = (int)polygons[p].x; at[1] = (int)polygons[p].y; }
	Select (NULL, -1); ResetCounters ();
	Mouse (at[0], at[1]); Click (K_MOUSE2, true); Click (K_MOUSE2, false); assert (EditorControls_BlocksEditor () && Selected (NULL) == 0);
	Choose ("Add Light Here"); assert (lights_created == 1);
	/* Looking around with the right button is not a click. */
	Select (NULL, -1); Mouse (at[0], at[1]); Click (K_MOUSE2, true); Mouse (at[0] + 30, at[1]); Click (K_MOUSE2, false);
	assert (!EditorControls_BlocksEditor () && selection.count == 0);
}

/* The move gizmo's arrows: 2001, 2002 and 2003 for X, Y and Z, 2000 for the
 * one in use. Each is a shaft and a square head; the head is the part
 * farthest from where the arrows meet. */
static int ArrowParts (int color)
{
	int n = 0;
	for (int i = 0; i < polygon_count; ++i) if (polygons[i].color == color) ++n;
	return n;
}
static int AnyArrows (void) { return ArrowParts (2000) + ArrowParts (2001) + ArrowParts (2002) + ArrowParts (2003); }
static void ArrowHead (int color, int *x, int *y)
{
	float centre[2] = {0, 0}; int parts = 0, best = -1; float far = -1;
	for (int i = 0; i < polygon_count; ++i) if (polygons[i].color >= 2000) { centre[0] += polygons[i].x; centre[1] += polygons[i].y; ++parts; }
	assert (parts); centre[0] /= parts; centre[1] /= parts;
	for (int i = 0; i < polygon_count; ++i)
	{
		const float dx = polygons[i].x - centre[0], dy = polygons[i].y - centre[1];
		if (polygons[i].color == color && dx * dx + dy * dy > far) { far = dx * dx + dy * dy; best = i; }
	}
	assert (best >= 0); *x = (int)lroundf (polygons[best].x); *y = (int)lroundf (polygons[best].y);
}
/* Arrows at the middle of the selection move it along one axis. */
static void TestGizmo (void)
{
	int x, y, cx, cy; char info[256];
	Scene (true);
	Draw (); assert (!AnyArrows ());
	/* One room selected: an arrow each for the two axes a top view shows, meeting at its middle. */
	ClickAt (8, 8); Draw ();
	assert (ArrowParts (2001) == 2 && ArrowParts (2002) == 2 && !ArrowParts (2003) && !ArrowParts (2000));
	Pixel (32, 32, &cx, &cy);
	ArrowHead (2001, &x, &y); assert (x == cx + 56 && y == cy);
	ArrowHead (2002, &x, &y); assert (x == cx && y == cy - 56);
	/* The X arrow moves along X only, whatever else the pointer does, and
	 * shows the move as it goes. */
	ResetCounters (); ArrowHead (2001, &x, &y);
	Mouse (x, y); Draw (); assert (ArrowParts (2000) == 2 && !ArrowParts (2001)); /* lit under the pointer */
	Click (K_MOUSE1, true); assert (selection.count == 1 && Selected (NULL) == 0);
	Mouse (x + 40, y - 30); Draw ();
	assert (BoxOutline (0, 48, 0, 111) == 4 && !BoxOutline (0, 0, 0, 111) && ArrowParts (2000) == 2 && ArrowParts (2002) == 2);
	ArrowHead (2000, &x, &y); assert (x == cx + 56 + 48 && y == cy); /* the gizmo travels with the selection */
	EditorUI_GetInfo (info, sizeof (info)); assert (strstr (info, "MOVE X +48"));
	Click (K_MOUSE1, false);
	assert (group_moves == 1 && group_delta[0] == 48 && group_delta[1] == 0 && group_delta[2] == 0 && !single_moves && boxes[0].mins[0] == 48);
	EditorUI_GetInfo (info, sizeof (info)); assert (!strstr (info, "MOVE"));
	/* The Y arrow, downward: the grid step is 16, and half a step does nothing. */
	ResetCounters (); Mouse (1, 1); Draw (); ArrowHead (2002, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 25, y + 7); Click (K_MOUSE1, false); assert (NothingChanged () && selection.count == 1);
	Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 25, y + 30); Click (K_MOUSE1, false);
	assert (group_moves == 1 && group_delta[0] == 0 && group_delta[1] == -32 && boxes[0].mins[1] == -32);
	/* Several items: the arrows stand at the middle of them all, and carry them all. */
	Scene (true); ClickAt (8, 8); CtrlClickAt (180, 12); CtrlClickAt (288, 16); Mouse (1, 1); Draw ();
	Pixel (144, 32, &cx, &cy); ArrowHead (2001, &x, &y); assert (x == cx + 56 && y == cy);
	ResetCounters (); Mouse (x, y); Click (K_MOUSE1, true); Mouse (x - 20, y); Draw ();
	assert (BoxOutline (0, -16, 0, 111) == 4 && BoxOutline (1, -16, 0, 111) == 4 && Marker (288 - 16, 16) == 15 && BoxOutline (2, 0, 0, 152) == 4);
	Click (K_MOUSE1, false);
	assert (group_moves == 1 && group_delta[0] == -16 && boxes[1].mins[0] == 112 && points[0][0] == 272 && selection.count == 3);
	/* Escape lets go of an arrow without moving anything. */
	ResetCounters (); Mouse (1, 1); Draw (); ArrowHead (2001, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 64, y); assert (EditorUI_CancelGesture ()); Click (K_MOUSE1, false);
	assert (NothingChanged () && selection.count == 3);
	Draw (); assert (BoxOutline (1, 0, 0, 111) == 4 && AnyArrows () == 4);
	/* A refused move says so and moves nothing. */
	ResetCounters (); reject_group_move = true; Mouse (1, 1); Draw (); ArrowHead (2002, &x, &y);
	Mouse (x, y); Click (K_MOUSE1, true); Mouse (x, y - 40); Click (K_MOUSE1, false);
	assert (!group_moves && boxes[1].mins[1] == 0 && strstr (EditorUI_GetStatus (), "Move rejected")); reject_group_move = false;
	/* An arrow is taken before what lies under it, and that is not outlined
	 * as hovered. With Ctrl the click goes through to it. */
	Scene (true); ClickAt (180, 12); Mouse (1, 1); Draw (); ArrowHead (2001, &x, &y);
	Pixel (160, 32, &cx, &cy); SetPoint (1, 160 + 56, 32, 32);
	Mouse (x, y); Draw (); assert (Marker (216, 32) == 111 && ArrowParts (2000) == 2);
	ResetCounters (); Click (K_MOUSE1, true); assert (Selected (NULL) == 1); Mouse (x + 16, y); Click (K_MOUSE1, false);
	assert (group_moves == 1 && PointSelected (NULL) == -1 && !single_point_moves);
	Scene (true); SetPoint (1, 160 + 56, 32, 32); ClickAt (180, 12);
	Click (K_CTRL, true); Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false); Click (K_CTRL, false);
	assert (selection.count == 2 && PointSelected (NULL) == 1 && NothingChanged ());
	/* No arrows with the Box or vertex tool, in a legacy brush map, during
	 * another drag, or when the document cannot move a selection. */
	Scene (true); ClickAt (8, 8); Mouse (1, 1); Draw (); assert (AnyArrows () == 4);
	Key ('b'); Draw (); assert (!AnyArrows ()); Key ('b');
	Key ('v'); Draw (); assert (!AnyArrows ()); Key ('v');
	sector_document = false; Draw (); assert (!AnyArrows ()); sector_document = true;
	Press (-16, 112); Pixel (80, 208, &x, &y); Mouse (x, y); Draw (); assert (!AnyArrows ()); EditorUI_CancelDrag (); Click (K_MOUSE1, false);
	Draw (); assert (AnyArrows () == 4);
	editor_ui_adapter_t api = *EditorUI_Adapter (); api.selection_translate = NULL;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (1, 1);
	Draw (); assert (selection.count == 1 && !AnyArrows ());
	/* From the front the arrows are X and Z. */
	Scene (true); ClickAt (8, 8); EditorUI_SetView (EDITOR_VIEW_FRONT); Mouse (1, 1); Draw ();
	assert (ArrowParts (2001) == 2 && ArrowParts (2003) == 2 && !ArrowParts (2002));
	ResetCounters (); ArrowHead (2003, &x, &y); Mouse (x, y); Click (K_MOUSE1, true); Mouse (x + 9, y - 33); Click (K_MOUSE1, false);
	assert (group_moves == 1 && group_delta[0] == 0 && group_delta[1] == 0 && group_delta[2] == 32);
	/* The 3D view has all three, and each moves along its own axis. */
	Scene (true); SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 40);
	Select (NULL, 0); Draw (); assert (ArrowParts (2001) == 2 && ArrowParts (2002) == 2 && ArrowParts (2003) == 2);
	for (int axis = 0; axis < 3; ++axis)
	{
		int base[2] = {0, 0}, parts = 0;
		Select (NULL, 0); SetBox (0, 256, -160, 0); ResetCounters (); Mouse (640, 40); Draw ();
		for (int i = 0; i < polygon_count; ++i) if (polygons[i].color >= 2000) { base[0] += (int)polygons[i].x; base[1] += (int)polygons[i].y; ++parts; }
		ArrowHead (2001 + axis, &x, &y);
		/* Drag the arrow outward along its own direction on screen. */
		const int dx = x - base[0] / parts, dy = y - base[1] / parts;
		Mouse (x, y); Draw (); assert (ArrowParts (2000) == 2);
		Click (K_MOUSE1, true); Mouse (x + dx * 2, y + dy * 2); Draw (); assert (HighlightedFaces () > 0 && ArrowParts (2000) == 2);
		Click (K_MOUSE1, false);
		assert (group_moves == 1 && !single_moves && group_delta[axis] != 0 && group_delta[(axis + 1) % 3] == 0 && group_delta[(axis + 2) % 3] == 0);
		assert (fmodf (fabsf (group_delta[axis]), 16) == 0);
	}
	/* How far: dragging an arrow's head to where it would be drawn with the
	 * room 64 units along moves the room those 64 units. */
	for (int axis = 1; axis < 3; ++axis)
	{
		int from[2], to[2];
		Select (NULL, 0); SetBox (0, 256, -160, 0); ResetCounters (); Mouse (640, 40); Draw (); ArrowHead (2001 + axis, &from[0], &from[1]);
		boxes[0].mins[axis] += 64; boxes[0].maxs[axis] += 64; Draw (); ArrowHead (2001 + axis, &to[0], &to[1]);
		boxes[0].mins[axis] -= 64; boxes[0].maxs[axis] -= 64;
		Mouse (from[0], from[1]); Click (K_MOUSE1, true); Mouse (to[0], to[1]);
		/* The move shows while the arrow is held, not only on release. */
		EditorUI_GetInfo (info, sizeof (info)); assert (strstr (info, axis == 1 ? "MOVE Y +64" : "MOVE Z +64"));
		Click (K_MOUSE1, false); assert (group_moves == 1 && group_delta[axis] == 64);
	}
}

static void Type (const char *text) { assert (EditorControls_TextInput (text)); }
static const drawn_texture_t *DrewTexture (size_t index)
{
	for (int i = 0; i < texture_count; ++i) if (textures_drawn[i].texture == (void *)(uintptr_t)(1000 + index)) return &textures_drawn[i];
	return NULL;
}
static size_t LibraryIndex (const char *name)
{
	for (size_t i = 0; i < fake_library.count; ++i) if (!strcmp (fake_library.items[i].name, name)) return i;
	assert (0); return 0;
}
/* The material browser: M opens a grid of every material, narrowed by a search. */
static void TestMaterialBrowser (void)
{
	int x, y;
	Scene (true);
	const editor_action_t *browse = EditorActions_Find ("material.browse");
	assert (browse && EditorActions_Enabled (browse) && !EditorControls_BlocksEditor ());
	Key ('m'); assert (EditorControls_BlocksEditor ());
	Frame ();
	/* Each material's own name under its picture, folders left off; the
	 * current one is selected and described in full below the grid. */
	assert (Drew ("Materials") && Drew ("Search:") && Drew ("stone1") && Drew ("brick_red") && Drew ("plaster") && Drew ("brick_yellow") && Drew ("*slime"));
	assert (Drew ("a_very_long_material_name_for_a_cell") && !Drew ("walls/plaster") && Drew ("stone1   textures/stone1.png"));
	/* Pictures arrive over the following frames: asked for when first drawn,
	 * made by the session a little later, then drawn. */
	assert (!texture_count && !thumbnail_asks[0]);
	Frame (); assert (!texture_count && thumbnail_asks[LibraryIndex ("stone1")] == 1 && thumbnail_asks[LibraryIndex ("walls/plaster")] == 1);
	Frame (); assert (!texture_count && thumbnail_asks[LibraryIndex ("stone1")] == 2);
	Frame (); assert (thumbnail_asks[LibraryIndex ("stone1")] == 3);
	assert (texture_count == 7 && DrewTexture (LibraryIndex ("stone1")) && DrewTexture (LibraryIndex ("liquids/*slime")));
	Frame (); assert (texture_count == 7 && thumbnail_asks[LibraryIndex ("stone1")] == 3); /* made once, not asked for again */
	assert (!EditorDialogs_MaterialTexture (0) && !EditorDialogs_MaterialTexture (-3) && !EditorDialogs_MaterialTexture (8) && !EditorDialogs_MaterialTexture (1 << 28));
	/* A picture is a square in its cell, above the name. */
	const drawn_texture_t *picture = DrewTexture (LibraryIndex ("stone1"));
	assert (TextAt ("stone1", &x, &y) && picture->w == picture->h && picture->w > 60 && picture->y + picture->h <= y && picture->x < x + 40 && picture->x + picture->w > x);
	/* Clicking a cell makes that material current at once. */
	assert (TextAt ("plaster", &x, &y)); Mouse (x, y - 40); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!strcmp (material_current, "walls/plaster") && EditorControls_BlocksEditor ());
	Frame (); assert (Drew ("walls/plaster   textures/walls/plaster.png"));
	/* The search narrows the grid as it is typed, in any case, across folders. */
	assert (TextAt ("Search:", &x, &y)); Mouse (x + 200, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	Type ("B"); Type ("r"); Type ("i"); Type ("c"); Type ("k"); Frame ();
	assert (Drew ("brick_red") && Drew ("brick_yellow") && !Drew ("plaster") && !Drew ("stone1") && Drew ("2 of 7 materials") && texture_count == 2);
	assert (DrewTexture (LibraryIndex ("brick_red")) && DrewTexture (LibraryIndex ("walls/brick_yellow"))); /* each cell has its own material's picture */
	/* While it is open no other dialog opens over it, and opening it again does not start it afresh. */
	EditorActions_Run (EditorActions_Find ("help.shortcuts")); EditorActions_Run (browse); Frame ();
	assert (!Drew ("Keyboard shortcuts") && Drew ("2 of 7 materials"));
	assert (!strcmp (material_current, "walls/plaster")); /* searching picks nothing */
	Type (" "); Type ("w"); Type ("a"); Type ("l"); Type ("l"); Type ("s"); Frame (); assert (Drew ("brick_yellow") && !Drew ("brick_red") && Drew ("1 of 7 materials"));
	/* Enter takes the first match and closes the browser. */
	Key (K_ENTER);
	assert (!EditorControls_BlocksEditor () && !strcmp (material_current, "walls/brick_yellow") && !strcmp (EditorUI_GetStatus (), "Material: walls/brick_yellow"));
	/* Opened again, the search is empty and the current material is selected. */
	Key ('m'); Frame (); assert (Drew ("plaster") && Drew ("stone1") && Drew ("walls/brick_yellow   textures/walls/brick_yellow.png"));
	/* Down from the search goes into the grid, where the arrows move by cell. */
	Key (K_DOWNARROW); Key (K_RIGHTARROW);
	assert (EditorControls_BlocksEditor () && strcmp (material_current, "walls/brick_yellow"));
	char after_arrow[EDITOR_MATERIAL_NAME_MAX]; snprintf (after_arrow, sizeof (after_arrow), "%s", material_current);
	/* A search that matches nothing shows nothing, and Enter then does nothing. */
	assert (TextAt ("Search:", &x, &y)); Mouse (x + 200, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	Type ("q"); Type ("q"); Frame (); assert (Drew ("0 of 7 materials") && !texture_count && !Drew ("stone1"));
	Key (K_ENTER); assert (EditorControls_BlocksEditor () && !strcmp (material_current, after_arrow));
	/* Rescan looks again: a material that has appeared is listed. */
	Key (K_BACKSPACE); Key (K_BACKSPACE); Frame (); assert (!Drew ("zz_new") && !rescans);
	assert (TextAt ("Rescan", &x, &y)); Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	Frame (); assert (rescans == 1 && Drew ("zz_new") && EditorControls_BlocksEditor () && !texture_count); /* pictures are made afresh */
	Frame (); Frame (); Frame (); assert (texture_count == 8);
	/* A rescan that finds the same number of materials still starts their pictures again. */
	Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false); Frame ();
	assert (rescans == 2 && !texture_count); Frame (); assert (thumbnail_asks[LibraryIndex ("stone1")] == 1);
	Frame (); Frame (); assert (texture_count == 8);
	/* A double click uses the material and closes. */
	assert (TextAt ("zz_new", &x, &y)); Mouse (x, y - 40); Click (K_MOUSE1, true); Click (K_MOUSE1, false); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!EditorControls_BlocksEditor () && !strcmp (material_current, "zz_new"));
	/* Close and Escape leave the current material as it is. */
	Key ('m'); Frame (); assert (TextAt ("Close", &x, &y)); Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!EditorControls_BlocksEditor () && !strcmp (material_current, "zz_new"));
	Key ('m'); assert (EditorControls_BlocksEditor () && Escape () && !EditorControls_BlocksEditor ());
	/* Not opened in the middle of a drag, nor a second time over itself. */
	Press (32, 32); Mouse (mouse_x + 16, mouse_y); EditorActions_Run (browse); assert (!EditorControls_BlocksEditor ()); Click (K_MOUSE1, false);
	/* The search has the keyboard as soon as the browser opens. Pictures
	 * that scroll or are searched out of view before they are made are not
	 * asked for again. */
	Scene (true); Key ('m'); Frame (); Frame (); assert (thumbnail_asks[LibraryIndex ("stone1")] == 1);
	Type ("b"); Type ("r"); Type ("i"); Type ("c"); Type ("k"); Frame (); Frame (); Frame (); Frame ();
	assert (texture_count == 2 && thumbnail_asks[LibraryIndex ("brick_red")] == 3 && thumbnail_asks[LibraryIndex ("stone1")] == 2);
	assert (Escape ());
	/* An empty library says where materials come from. */
	EditorMaterials_Free (&fake_library); Key ('m'); Frame (); assert (Drew ("No materials found. Put images in the game's textures folder, or WAD files beside its maps."));
	assert (Escape ());
	/* A document that offers no materials has no browser. */
	editor_ui_adapter_t api = *EditorUI_Adapter (); api.materials = NULL;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (640, 360);
	assert (!EditorActions_Enabled (EditorActions_Find ("material.browse")));
}

/* The current material goes on the selected volumes, or on the face chosen
 * with the face tool; a face's material can be picked up from it. */
static void TestApplyMaterial (void)
{
	int x, y; char info[256];
	Scene (true);
	const editor_action_t *apply = EditorActions_Find ("face.material"), *pick = EditorActions_Find ("face.pick_material");
	assert (apply && pick && !EditorActions_Enabled (apply) && !EditorActions_Enabled (pick) && !EditorUI_CanApplyMaterial () && !EditorUI_ApplyMaterial ());
	/* A light has no faces; a room has. */
	ClickAt (288, 16); assert (!EditorActions_Enabled (apply));
	ClickAt (8, 8); assert (EditorActions_Enabled (apply) && !EditorActions_Enabled (pick));
	Key ('t'); assert (selection_applies == 1 && !face_applies && !strcmp (applied_material, "stone1"));
	/* Rooms and a light together: the rooms get it. */
	CtrlClickAt (180, 12); CtrlClickAt (288, 16); assert (selection.count == 3 && EditorActions_Enabled (apply));
	/* From the browser: Enter or a double click applies the material picked. */
	Key ('m'); Frame (); assert (TextAt ("plaster", &x, &y)); Mouse (x, y - 40); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (selection_applies == 1); /* picking alone applies nothing */
	Key (K_ENTER); assert (!EditorControls_BlocksEditor () && selection_applies == 2 && !strcmp (applied_material, "walls/plaster"));
	Key ('m'); Frame (); assert (TextAt ("brick_red", &x, &y)); Mouse (x, y - 40);
	Click (K_MOUSE1, true); Click (K_MOUSE1, false); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!EditorControls_BlocksEditor () && selection_applies == 3 && !strcmp (applied_material, "brick_red"));
	/* So does Enter straight from the search, which takes the first match. */
	Key ('m'); Type ("s"); Type ("l"); Type ("i"); Type ("m"); Type ("e"); Key (K_ENTER);
	assert (!EditorControls_BlocksEditor () && selection_applies == 4 && !strcmp (applied_material, "liquids/*slime"));
	selection_applies = 3;
	/* The Apply button does the same; Use only makes it current. */
	Key ('m'); Frame (); assert (TextAt ("metal_floor", &x, &y)); Mouse (x, y - 40); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	Frame (); assert (TextAt ("Use", &x, &y)); Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!EditorControls_BlocksEditor () && selection_applies == 3 && !strcmp (material_current, "metal_floor") && !strcmp (EditorUI_GetStatus (), "Material: metal_floor"));
	Key ('m'); Frame (); assert (TextAt ("Apply", &x, &y)); Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (!EditorControls_BlocksEditor () && selection_applies == 4 && !strcmp (applied_material, "metal_floor"));
	/* A refusal the document does not explain gets a message. */
	reject_apply = true; Key ('t'); assert (selection_applies == 4 && !strcmp (EditorUI_GetStatus (), "Could not apply the material")); reject_apply = false;
	/* Not in the middle of a drag, and not with a tool that has no selection of volumes. */
	Press (8, 8); Mouse (mouse_x + 16, mouse_y); EditorActions_Run (apply); assert (selection_applies == 4); Click (K_MOUSE1, false);
	Key ('v'); assert (!EditorActions_Enabled (apply)); Key ('v');
	/* With nothing it can go on, the browser's Apply is greyed and Enter just makes the material current. */
	Select (NULL, -1); Key ('m'); Frame (); assert (TextAt ("Apply", &x, &y)); Mouse (x, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	assert (EditorControls_BlocksEditor () && selection_applies == 4);
	assert (TextAt ("Search:", &x, &y)); Mouse (x + 200, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
	Key (K_ENTER); assert (!EditorControls_BlocksEditor () && selection_applies == 4 && strstr (EditorUI_GetStatus (), "Material: "));
	/* A document that cannot apply to a selection: only a face will do. */
	editor_ui_adapter_t api = *EditorUI_Adapter (); api.selection_apply_material = NULL;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (640, 360);
	ClickAt (40, 40); assert (selection.count == 1 && !EditorActions_Enabled (EditorActions_Find ("face.material"))); /* the drag above moved the room */

	/* The face tool, in the 3D view: the material goes on the chosen face alone. */
	Scene (true); SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 40);
	int at[2][2];
	for (int i = 0; i < 2; ++i)
	{
		Select (NULL, i); Draw (); at[i][0] = -1;
		for (int p = 0; p < polygon_count && at[i][0] < 0; ++p) if (SelectedFace (p)) { at[i][0] = (int)polygons[p].x; at[i][1] = (int)polygons[p].y; }
		assert (at[i][0] >= 0);
	}
	Select (NULL, -1); Key ('f'); assert (!EditorActions_Enabled (apply) && !EditorActions_Enabled (pick));
	Mouse (at[1][0], at[1][1]); Key (K_MOUSE1); assert (Selected (NULL) == 1 && EditorActions_Enabled (apply) && EditorActions_Enabled (pick));
	EditorUI_GetInfo (info, sizeof (info)); assert (strstr (info, "  MAT metal_floor"));
	snprintf (material_current, sizeof (material_current), "brick_red");
	Key ('t'); assert (face_applies == 1 && !selection_applies && applied_sector == 1 && applied_face >= 0 && !strcmp (applied_material, "brick_red"));
	assert (!strcmp (EditorUI_GetStatus (), "Face material updated"));
	/* Shift+T picks the face's material up, to be put elsewhere. */
	Click (K_SHIFT, true); Key ('t'); Click (K_SHIFT, false);
	assert (!strcmp (material_current, "metal_floor") && !strcmp (EditorUI_GetStatus (), "Material: metal_floor") && face_applies == 1);
	Mouse (at[0][0], at[0][1]); Key (K_MOUSE1); assert (Selected (NULL) == 0);
	EditorUI_GetInfo (info, sizeof (info)); assert (strstr (info, "  MAT walls/plaster"));
	Key ('t'); assert (face_applies == 2 && applied_sector == 0 && !strcmp (applied_material, "metal_floor"));
	/* From the browser too. */
	Key ('m'); Frame (); assert (TextAt ("zz_never", &x, &y) == false && TextAt ("stone1", &x, &y)); Mouse (x, y - 40);
	Click (K_MOUSE1, true); Click (K_MOUSE1, false); Key (K_ENTER);
	assert (face_applies == 3 && !strcmp (applied_material, "stone1") && !selection_applies);
	/* Ctrl collects faces: the material goes on all of them, and X extrudes
	 * every chosen face along its own normal. */
	Click (K_CTRL, true); Mouse (at[1][0], at[1][1]); Key (K_MOUSE1); Click (K_CTRL, false);
	snprintf (material_current, sizeof (material_current), "stone1");
	Key ('t'); assert (face_applies == 5 && !selection_applies && !strcmp (EditorUI_GetStatus (), "stone1 applied to 2 faces"));
	const editor_action_t *extrude = EditorActions_Find ("face.extrude");
	assert (extrude && EditorActions_Enabled (extrude));
	Key ('x'); assert (face_moves == 2);
	/* A document that cannot change a face's material can still have one read. */
	editor_ui_adapter_t fixed = *EditorUI_Adapter (); fixed.sector_apply_material = NULL; EditorUI_SetAdapter (&fixed);
	if (!EditorActions_Checked (EditorActions_Find ("tool.face"))) Key ('f');
	Mouse (at[1][0], at[1][1]); Key (K_MOUSE1);
	assert (Selected (NULL) == 1 && !EditorActions_Enabled (EditorActions_Find ("face.material")) && EditorActions_Enabled (EditorActions_Find ("face.pick_material")));
	Key ('f');
}

/* Merge Rooms needs two or more volumes and nothing else. */
/* The 3D view shows each face with its material once the picture is there. */
static int SolidFaces (void)
{
	int n = 0;
	for (int i = 0; i < polygon_count; ++i) if (polygons[i].depth_write) ++n;
	return n;
}
static void TestTexturedView (void)
{
	const editor_action_t *show = EditorActions_Find ("view.materials");
	Scene (true);
	SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 360);
	assert (show && EditorActions_Enabled (show) && EditorActions_Checked (show));
	/* Until a picture is ready its faces are flat, and are asked for again. */
	Draw ();
	const int faces = SolidFaces ();
	assert (faces >= 4 && !world_count && !world_begins && !world_ends && picture_asks == faces);
	pictures_ready = true; picture_asks = 0; Draw ();
	assert (world_count == faces && !SolidFaces () && world_begins == 1 && world_ends == 1 && picture_asks == faces);
	/* Within the scene, and before anything that is drawn over the faces. */
	float scene[4]; EditorUI_GetViewport (scene);
	assert (world_rect[0] == (int)scene[0] && world_rect[1] == (int)scene[1]);
	assert (world_rect[2] == (int)(scene[0] + scene[2]) && world_rect[3] == (int)(scene[1] + scene[3]));
	assert (world_rect[0] > 0 && world_rect[1] > 0 && world_rect[2] > world_rect[0] && world_rect[3] > world_rect[1] && flat_when_world_began == 0);
	int plaster = 0, metal = 0;
	for (int i = 0; i < world_count; ++i)
	{
		const drawn_world_t *drawn = &world_drawn[i];
		const int box = drawn->texture == PLASTER_PICTURE ? 0 : 1;
		assert (drawn->count == 4 && (drawn->texture == PLASTER_PICTURE || drawn->texture == METAL_PICTURE));
		if (box) ++metal; else ++plaster;
		/* The face as it is in the world: four corners of its box, flat on one axis. */
		int flat_axis = -1;
		for (int axis = 0; axis < 3; ++axis)
		{
			qboolean flat = true;
			for (int v = 0; v < 4; ++v)
			{
				assert (drawn->xyz[v][axis] == boxes[box].mins[axis] || drawn->xyz[v][axis] == boxes[box].maxs[axis]);
				if (drawn->xyz[v][axis] != drawn->xyz[0][axis]) flat = false;
			}
			if (flat) { assert (flat_axis < 0); flat_axis = axis; }
		}
		assert (flat_axis >= 0);
		/* Each corner is where the compiler would put it on the picture. */
		float normal[3] = {0, 0, 0}, expected[2]; normal[flat_axis] = 1;
		for (int v = 0; v < 4; ++v)
		{
			EditorMaterials_WorldUV (normal, drawn->xyz[v], NULL, box ? 64 : 128, 64, expected);
			assert (drawn->st[v][0] == expected[0] && drawn->st[v][1] == expected[1]);
		}
		/* Shaded by which way it faces, and never black. */
		assert (drawn->rgb[0] == drawn->rgb[1] && drawn->rgb[1] == drawn->rgb[2] && drawn->rgb[0] >= 0.55f && drawn->rgb[0] <= 1);
	}
	assert (plaster > 0 && metal > 0);
	{
		/* A floor is lit more than a wall. */
		float floor_light = 0, wall_light = 2;
		for (int i = 0; i < world_count; ++i)
		{
			const qboolean level = world_drawn[i].xyz[0][2] == world_drawn[i].xyz[1][2] && world_drawn[i].xyz[1][2] == world_drawn[i].xyz[2][2];
			if (level) floor_light = world_drawn[i].rgb[0]; else if (world_drawn[i].rgb[0] < wall_light) wall_light = world_drawn[i].rgb[0];
		}
		assert (floor_light > wall_light);
	}
	/* A selected room keeps its pictures under the wash of the selection. */
	Select (NULL, 0); Draw ();
	assert (world_count == faces && HighlightedFaces () == plaster && !SolidFaces ());
	for (int i = 0; i < polygon_count; ++i) assert (!SelectedFace (i) || i >= flat_when_world_began);
	Select (NULL, -1);
	/* A material without a picture is flat among the others. */
	metal_missing = true; Draw ();
	assert (world_count == plaster && SolidFaces () == metal && world_begins == 1 && flat_when_world_began == metal);
	for (int i = 0; i < world_count; ++i) assert (world_drawn[i].texture == PLASTER_PICTURE);
	metal_missing = false;
	pictures_ready = false; Draw (); assert (!world_count && SolidFaces () == faces);
	/* Without a projection every face is flat rather than missing. */
	pictures_ready = true; no_projection = true; Draw (); assert (!world_count && !world_begins && !world_ends && SolidFaces () == faces);
	no_projection = false;
	/* Turned off, nothing is asked for and every face is flat; and on again. */
	pictures_ready = true; picture_asks = 0;
	assert (EditorActions_Run (show) && !EditorActions_Checked (show) && !strcmp (EditorUI_GetStatus (), "3D view: flat colours"));
	Draw (); assert (!world_count && !world_begins && SolidFaces () == faces && !picture_asks);
	assert (EditorActions_Run (show) && EditorActions_Checked (show) && !strcmp (EditorUI_GetStatus (), "3D view: materials"));
	Draw (); assert (world_count == faces && !SolidFaces ());
	/* A prop that can move is laid from its own middle, as it is compiled;
	 * a static one and a room from the world's origin. */
	for (int type = 0; type <= 3; ++type) /* a room, and a static, a dynamic and a movable prop */
	{
		const qboolean local = type >= 2;
		prop_types[1] = type; Draw ();
		int checked = 0;
		for (int i = 0; i < world_count; ++i)
		{
			const drawn_world_t *drawn = &world_drawn[i];
			const int box = drawn->texture == PLASTER_PICTURE ? 0 : 1;
			float normal[3] = {0, 0, 0}, expected[2];
			for (int axis = 0; axis < 3; ++axis)
				if (drawn->xyz[0][axis] == drawn->xyz[1][axis] && drawn->xyz[1][axis] == drawn->xyz[2][axis]) normal[axis] = 1;
			for (int v = 0; v < 4; ++v)
			{
				float point[3];
				for (int axis = 0; axis < 3; ++axis)
					point[axis] = drawn->xyz[v][axis] - (box && local ? (boxes[1].mins[axis] + boxes[1].maxs[axis]) * 0.5f : 0);
				EditorMaterials_WorldUV (normal, point, NULL, box ? 64 : 128, 64, expected);
				assert (drawn->st[v][0] == expected[0] && drawn->st[v][1] == expected[1]);
				++checked;
			}
		}
		assert (checked == faces * 4);
	}
	prop_types[1] = 0;
	/* A room being dragged is drawn where it is going. */
	int at[2] = {-1, -1};
	Select (NULL, 0); Draw ();
	for (int p = 0; p < polygon_count && at[0] < 0; ++p) if (SelectedFace (p)) { at[0] = (int)polygons[p].x; at[1] = (int)polygons[p].y; }
	assert (at[0] >= 0);
	Mouse (at[0], at[1]); Click (K_MOUSE1, true); Mouse (at[0] + 150, at[1]); Draw ();
	{
		qboolean moved = false;
		for (int i = 0; i < world_count && !moved; ++i)
			if (world_drawn[i].texture == PLASTER_PICTURE)
				for (int v = 0; v < 4; ++v)
					if (world_drawn[i].xyz[v][1] != boxes[0].mins[1] && world_drawn[i].xyz[v][1] != boxes[0].maxs[1]) moved = true;
		assert (moved);
	}
	assert (EditorUI_CancelGesture ()); Click (K_MOUSE1, false); assert (NothingChanged ());
	/* A movable prop being dragged takes its pictures with it: the same
	 * places on the picture, somewhere else in the world. */
	{
		drawn_world_t still[countof (world_drawn)]; int still_count;
		prop_types[0] = 3; Select (NULL, 0); Draw ();
		memcpy (still, world_drawn, sizeof (still)); still_count = world_count;
		Mouse (at[0], at[1]); Click (K_MOUSE1, true); Mouse (at[0] + 150, at[1]); Draw ();
		assert (world_count == still_count);
		qboolean moved = false;
		for (int i = 0; i < world_count; ++i)
		{
			assert (world_drawn[i].texture == still[i].texture);
			if (world_drawn[i].texture != PLASTER_PICTURE) continue;
			for (int v = 0; v < 4; ++v)
			{
				assert (world_drawn[i].st[v][0] == still[i].st[v][0] && world_drawn[i].st[v][1] == still[i].st[v][1]);
				if (world_drawn[i].xyz[v][1] != still[i].xyz[v][1]) moved = true;
			}
		}
		assert (moved);
		assert (EditorUI_CancelGesture ()); Click (K_MOUSE1, false); assert (NothingChanged ());
		prop_types[0] = 0; Select (NULL, -1);
	}
	/* The other views have no pictures, and a brush document none anywhere. */
	EditorUI_SetView (EDITOR_VIEW_TOP); picture_asks = 0; Draw (); assert (!world_count && !world_begins && !picture_asks);
	EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); sector_document = false;
	assert (!EditorActions_Enabled (show));
	Draw (); assert (!world_count && !picture_asks);
	sector_document = true;
}

/* The texts of the alignment dialog's six fields, in order: they are drawn
 * to the right of their names. */
static qboolean AlignmentFields (const char *shift_x, const char *shift_y, const char *scale_x, const char *scale_y, const char *rotation,
	const char *emission)
{
	static const char *const names[6] = {"Shift X", "Shift Y", "Scale X", "Scale Y", "Rotation", "Emission"};
	const char *want[6] = {shift_x, shift_y, scale_x, scale_y, rotation, emission};
	Frame ();
	for (int f = 0; f < 6; ++f)
	{
		int x, y; qboolean found = false;
		if (!TextAt (names[f], &x, &y)) return false;
		for (int i = 0; i < text_count && !found; ++i)
			found = fabsf (text_at[i][1] + 3 - y) < 6 && text_at[i][0] > x + 40 && !strcmp (texts[i], want[f]);
		if (!found) return false;
	}
	return true;
}
static int TextCount (const char *text)
{
	int n = 0;
	for (int i = 0; i < text_count; ++i) if (!strcmp (texts[i], text)) ++n;
	return n;
}
static void ClickText (const char *text, int dx)
{
	int x, y; Frame (); assert (TextAt (text, &x, &y)); Mouse (x + dx, y); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
}
/* Put a number in one of the dialog's fields: click in it, clear it, type. */
static void EnterField (const char *name, const char *value)
{
	ClickText (name, 120); Key (K_END);
	for (int i = 0; i < 24; ++i) Key (K_BACKSPACE);
	for (const char *c = value; *c; ++c) { const char one[2] = {*c, 0}; Type (one); }
}
static void TestAlignment (void)
{
	const editor_action_t *align = EditorActions_Find ("face.align"), *fit = EditorActions_Find ("face.fit");
	double got[EDITOR_UI_ALIGNMENT_VALUES];
	Scene (true); SetBox (0, 256, -160, 0); SetBox (1, 256, 96, 0); box_count = 2; point_count = 0;
	const vec3_t origin = {0, 0, 0}; EditorUI_Focus (origin); EditorUI_SetView (EDITOR_VIEW_PERSPECTIVE); Mouse (640, 40);
	int at[2] = {-1, -1};
	Select (NULL, 1); Draw ();
	for (int p = 0; p < polygon_count && at[0] < 0; ++p) if (SelectedFace (p)) { at[0] = (int)polygons[p].x; at[1] = (int)polygons[p].y; }
	assert (at[0] >= 0 && align && fit);
	/* Only for a face chosen with the face tool. */
	assert (!EditorActions_Enabled (align) && !EditorActions_Enabled (fit) && !EditorUI_CanAlignFace () && !EditorUI_CanFitFace ());
	assert (!EditorUI_FaceAlignment (got) && got[0] == 0 && got[1] == 0 && got[2] == 1 && got[3] == 1 && got[4] == 0 && got[5] == 1);
	static const double some[EDITOR_UI_ALIGNMENT_VALUES] = {1, 2, 3, 4, 5, 6};
	assert (!EditorUI_SetFaceAlignment (some) && !EditorUI_FitFace () && !alignment_sets && !fits);
	Click (K_CTRL, true); Key ('t'); Click (K_CTRL, false); assert (!EditorControls_BlocksEditor ());
	Select (NULL, -1); Key ('f'); assert (!EditorActions_Enabled (align));
	Mouse (at[0], at[1]); Key (K_MOUSE1); assert (Selected (NULL) == 1 && EditorActions_Enabled (align) && EditorActions_Enabled (fit));
	int chosen = -1;
	{
		/* Which face that was: the one a change lands on. */
		assert (EditorUI_SetFaceAlignment (some) && alignment_sets == 1);
		for (int face = 0; face < 6; ++face) if (face_alignments[1][face][4] == 5) { assert (chosen < 0); chosen = face; }
		assert (chosen >= 0 && EditorUI_FaceAlignment (got) && !memcmp (got, some, sizeof (some)));
		static const double none[EDITOR_UI_ALIGNMENT_VALUES] = {0, 0, 1, 1, 0, 1};
		assert (EditorUI_SetFaceAlignment (none) && alignment_sets == 2 && EditorUI_FaceAlignment (got) && !memcmp (got, none, sizeof (none)));
		alignment_sets = 0;
	}
	/* Ctrl+T opens the dialog on the face's numbers. */
	Click (K_CTRL, true); Key ('t'); Click (K_CTRL, false);
	assert (EditorControls_BlocksEditor () && AlignmentFields ("0", "0", "1", "1", "0", "1"));
	/* A number and Enter puts it on the face; the dialog stays, showing what the face took. */
	EnterField ("Shift X", "8"); Key (K_ENTER);
	assert (alignment_sets == 1 && face_alignments[1][chosen][0] == 8 && EditorControls_BlocksEditor () && AlignmentFields ("8", "0", "1", "1", "0", "1"));
	EnterField ("Shift Y", "-16"); EnterField ("Scale X", "2"); EnterField ("Scale Y", "0.5"); EnterField ("Rotation", "30");
	assert (alignment_sets == 1); /* nothing until it is asked for */
	ClickText ("Apply", 0);
	{
		static const double want[EDITOR_UI_ALIGNMENT_VALUES] = {8, -16, 2, 0.5, 30, 1};
		assert (alignment_sets == 2 && !memcmp (face_alignments[1][chosen], want, sizeof (want)) && AlignmentFields ("8", "-16", "2", "0.5", "30", "1"));
	}
	/* What is not a number is said, and nothing changes. */
	int x, y;
	EnterField ("Rotation", "steep"); Key (K_ENTER); Frame ();
	assert (alignment_sets == 2 && TextAt ("Rotation is not a number", &x, &y) && EditorControls_BlocksEditor ());
	EnterField ("Rotation", ""); Key (K_ENTER); Frame (); assert (alignment_sets == 2 && TextAt ("Rotation is not a number", &x, &y));
	EnterField ("Rotation", "45 degrees"); Key (K_ENTER); Frame (); assert (alignment_sets == 2 && TextAt ("Rotation is not a number", &x, &y));
	EnterField ("Rotation", "30"); EnterField ("Scale Y", "1e"); Key (K_ENTER); Frame ();
	assert (alignment_sets == 2 && TextAt ("Scale Y is not a number", &x, &y) && !TextAt ("Rotation is not a number", &x, &y));
	/* What the document refuses is said in its words; a good value clears the message. */
	EnterField ("Scale Y", "1000"); Key (K_ENTER); Frame ();
	/* In the dialog as well as on the status line behind it. */
	assert (alignment_sets == 2 && TextCount (alignment_refusal) == 2 && face_alignments[1][chosen][3] == 0.5);
	session_status = "Ready";
	EnterField ("Scale Y", "4"); Key (K_ENTER); Frame ();
	assert (alignment_sets == 3 && face_alignments[1][chosen][3] == 4 && !TextAt (alignment_refusal, &x, &y) && AlignmentFields ("8", "-16", "2", "4", "30", "1"));
	/* The face's light: a multiplier of its material's emission, checked like the rest. */
	EnterField ("Emission", "bright"); Key (K_ENTER); Frame ();
	assert (alignment_sets == 3 && TextAt ("Emission is not a number", &x, &y));
	EnterField ("Emission", "0"); Key (K_ENTER); Frame ();
	assert (alignment_sets == 3 && TextCount (emission_refusal) == 2 && face_alignments[1][chosen][5] == 1);
	session_status = "Ready";
	EnterField ("Emission", "4"); Key (K_ENTER); Frame ();
	assert (alignment_sets == 4 && face_alignments[1][chosen][5] == 4 && face_alignments[1][chosen][3] == 4 &&
		!TextAt (emission_refusal, &x, &y) && AlignmentFields ("8", "-16", "2", "4", "30", "4"));
	/* A refusal without a reason gets one. */
	reject_alignment = true; Key (K_ENTER); Frame ();
	assert (alignment_sets == 4 && TextCount ("Could not align the material") == 2);
	ClickText ("Fit", 0); Frame (); assert (!fits && TextCount ("Could not fit the material to the face") == 2);
	reject_alignment = false;
	/* Fit and Reset, each shown at once. */
	ClickText ("Fit", 0);
	assert (fits == 1 && EditorControls_BlocksEditor () && AlignmentFields ("16", "0", "2", "0.5", "0", "4") && !TextAt ("Could not fit the material to the face", &x, &y));
	ClickText ("Reset", 0);
	assert (alignment_sets == 5 && AlignmentFields ("0", "0", "1", "1", "0", "1") && !EditorUI_FaceAlignment (got) == false);
	{
		static const double none[EDITOR_UI_ALIGNMENT_VALUES] = {0, 0, 1, 1, 0, 1};
		assert (!memcmp (face_alignments[1][chosen], none, sizeof (none)));
	}
	/* While it is open no other dialog opens over it. */
	EditorDialogs_Materials (); Frame (); assert (!TextAt ("Search:", &x, &y));
	/* A message does not outlast the dialog. */
	EnterField ("Rotation", "steep"); Key (K_ENTER); Frame (); assert (TextCount ("Rotation is not a number") == 1);
	ClickText ("Close", 0); assert (!EditorControls_BlocksEditor ());
	Click (K_CTRL, true); Key ('t'); Click (K_CTRL, false); Frame ();
	assert (EditorControls_BlocksEditor () && !TextCount ("Rotation is not a number") && AlignmentFields ("0", "0", "1", "1", "0", "1"));
	ClickText ("Close", 0); assert (!EditorControls_BlocksEditor ());
	/* Ctrl+Shift+T fits without the dialog. */
	Click (K_CTRL, true); Click (K_SHIFT, true); Key ('t'); Click (K_SHIFT, false); Click (K_CTRL, false);
	assert (fits == 2 && !EditorControls_BlocksEditor () && face_alignments[1][chosen][0] == 16);
	/* The chosen face is painted over while it is a flat colour, and only
	 * washed once it shows its material, which is what is being aligned. */
	{
		int solid = 0, washed = 0;
		Draw ();
		for (int p = 0; p < polygon_count; ++p) if (!polygons[p].depth_write && polygons[p].color == 111) { if (polygons[p].alpha == 1) ++solid; else if (SelectedFace (p)) ++washed; }
		assert (solid == 1 && !washed);
		pictures_ready = true; Draw (); solid = washed = 0;
		for (int p = 0; p < polygon_count; ++p) if (!polygons[p].depth_write && polygons[p].color == 111) { if (polygons[p].alpha == 1) ++solid; else if (SelectedFace (p)) ++washed; }
		assert (!solid && washed == 1);
	}
	/* The 3D view lays that face as it is aligned, and only that face. */
	pictures_ready = true; Draw ();
	int aligned_faces = 0;
	for (int i = 0; i < world_count; ++i)
	{
		const drawn_world_t *drawn = &world_drawn[i];
		const int box = drawn->texture == PLASTER_PICTURE ? 0 : 1;
		float normal[3] = {0, 0, 0}, plain[2], laid[2]; qboolean is_plain = true, is_laid = true;
		for (int axis = 0; axis < 3; ++axis)
			if (drawn->xyz[0][axis] == drawn->xyz[1][axis] && drawn->xyz[1][axis] == drawn->xyz[2][axis]) normal[axis] = 1;
		for (int v = 0; v < 4; ++v)
		{
			EditorMaterials_WorldUV (normal, drawn->xyz[v], NULL, box ? 64 : 128, 64, plain);
			EditorMaterials_WorldUV (normal, drawn->xyz[v], face_alignments[1][chosen], box ? 64 : 128, 64, laid);
			if (drawn->st[v][0] != plain[0] || drawn->st[v][1] != plain[1]) is_plain = false;
			if (drawn->st[v][0] != laid[0] || drawn->st[v][1] != laid[1]) is_laid = false;
		}
		assert (is_plain != is_laid);
		if (is_laid) { assert (box == 1); ++aligned_faces; }
	}
	assert (aligned_faces == 1);
	/* Not in the middle of a drag of the face itself. */
	{
		const int sets = alignment_sets, fitted = fits;
		Mouse (at[0], at[1]); Click (K_MOUSE1, true); Mouse (at[0] + 60, at[1] + 20);
		assert (EditorUI_CanAlignFace () && !EditorUI_SetFaceAlignment (some) && !EditorUI_FitFace () && alignment_sets == sets && fits == fitted);
		assert (EditorUI_CancelGesture ()); Click (K_MOUSE1, false);
		assert (EditorUI_SetFaceAlignment (some) && alignment_sets == sets + 1);
	}
	/* Without a face the dialog does not open, however it is asked for. */
	Key ('f'); EditorDialogs_Alignment (); assert (!EditorControls_BlocksEditor ());
	/* A document that cannot fit can still be aligned by hand; one that
	 * cannot be aligned offers neither. A change of adapter starts the tools
	 * afresh, so the face is chosen again each time. */
#define CHOOSE_FACE() do { if (!EditorActions_Checked (EditorActions_Find ("tool.face"))) Key ('f'); Mouse (at[0], at[1]); Key (K_MOUSE1); assert (Selected (NULL) == 1); } while (0)
	Select (NULL, -1); CHOOSE_FACE (); assert (EditorActions_Enabled (align) && EditorActions_Enabled (fit));
	editor_ui_adapter_t api = *EditorUI_Adapter (); api.sector_fit_face = NULL; EditorUI_SetAdapter (&api); CHOOSE_FACE ();
	assert (EditorActions_Enabled (align) && !EditorActions_Enabled (fit) && !EditorUI_FitFace ());
	Click (K_CTRL, true); Key ('t'); Click (K_CTRL, false); assert (EditorControls_BlocksEditor ());
	ClickText ("Fit", 0); Frame (); /* greyed: nothing happens, and nothing is said */
	assert (fits == 2 && !TextAt ("Could not fit the material to the face", &x, &y) && TextCount ("Ready") == 1 && EditorControls_BlocksEditor ());
	ClickText ("Close", 0); assert (!EditorControls_BlocksEditor ());
	api.sector_fit_face = FitFace; api.sector_set_face_alignment = NULL; EditorUI_SetAdapter (&api); CHOOSE_FACE ();
	assert (!EditorActions_Enabled (align) && !EditorActions_Enabled (fit) && !EditorUI_SetFaceAlignment (some));
	Click (K_CTRL, true); Key ('t'); Click (K_CTRL, false); assert (!EditorControls_BlocksEditor ());
	api.sector_set_face_alignment = SetFaceAlignment; api.sector_face_alignment = NULL; EditorUI_SetAdapter (&api); CHOOSE_FACE ();
	assert (!EditorActions_Enabled (align) && !EditorActions_Enabled (fit));
	/* A brush document has no faces to align. */
	api.sector_face_alignment = FaceAlignment; EditorUI_SetAdapter (&api); CHOOSE_FACE (); assert (EditorActions_Enabled (align));
	sector_document = false; assert (!EditorActions_Enabled (align) && !EditorActions_Enabled (fit)); sector_document = true;
	Key ('f');
#undef CHOOSE_FACE
}

/* A document's entities for the inspector's list of properties: the map
 * itself, a light that is point 1, and the player start. */
static editor_map_t fake_entities;
static int			property_sets;
static char			property_set_key[64], property_set_value[EDITOR_PROP_VALUE_MAX];
static qboolean		reject_property;
static const editor_map_entity_t *FakeEntity (void *ctx, int index)
{ (void)ctx; return index >= 0 && (size_t)index < fake_entities.num_entities ? &fake_entities.entities[index] : NULL; }
static int FakeSpawn (void *ctx) { (void)ctx; return 2; }
static qboolean FakeSetProperty (void *ctx, int index, const char *key, const char *value)
{
	(void)ctx;
	if (reject_property) return false;
	if (!strcmp (key, "style") && !strcmp (value, "13")) { session_status = "Style 13 is unlucky"; return false; }
	++property_sets; snprintf (property_set_key, sizeof (property_set_key), "%s", key); snprintf (property_set_value, sizeof (property_set_value), "%s", value);
	editor_map_entity_t *entity = &fake_entities.entities[index];
	return *value ? EditorMap_SetProperty (entity, key, value) : EditorMap_RemoveProperty (entity, key);
}
/* The text in the field beside a label, or NULL if the label is not drawn. */
static const char *FieldValue (const char *label)
{
	int x, y;
	Frame ();
	if (!TextAt (label, &x, &y)) return NULL;
	for (int i = 0; i < text_count; ++i)
		if (fabsf (text_at[i][1] + 3 - y) < 6 && text_at[i][0] > x + 40) return texts[i];
	return "";
}
static qboolean Field (const char *label, const char *value)
{
	const char *shown = FieldValue (label);
	return shown && !strcmp (shown, value);
}
static void TestProperties (void)
{
	size_t world, light, start; int x;
	Scene (true);
	EditorMap_Free (&fake_entities);
	assert (EditorMap_AddEntity (&fake_entities, "worldspawn", &world) && EditorMap_AddEntity (&fake_entities, "light", &light) && EditorMap_AddEntity (&fake_entities, "info_player_start", &start));
	assert (world == 0 && light == 1 && start == 2);
	editor_map_entity_t *w = &fake_entities.entities[0], *l = &fake_entities.entities[1], *p = &fake_entities.entities[2];
	assert (EditorMap_SetProperty (w, "message", "Test map") && EditorMap_SetProperty (w, "wad", "walls.wad") && EditorMap_SetProperty (w, "_sunlight", "200") && EditorMap_SetProperty (w, "sounds", "4"));
	assert (EditorMap_SetProperty (l, "origin", "288 96 32") && EditorMap_SetProperty (l, "light", "450") && EditorMap_SetProperty (l, "_color", "1 0.5 0.25") &&
		EditorMap_SetProperty (l, "softangle", "12") && EditorMap_SetProperty (l, "custom_key", "hello"));
	assert (EditorMap_SetProperty (p, "origin", "0 0 32") && EditorMap_SetProperty (p, "angle", "90"));
	editor_ui_adapter_t api = *EditorUI_Adapter ();
	api.entity = FakeEntity; api.entity_set_property = FakeSetProperty; api.spawn_entity = FakeSpawn;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (640, 360);
	property_sets = 0; reject_property = false; session_status = "Ready";

	/* Nothing selected: the map's own properties, then the player start's.
	 * What the map says, the game's default for what it does not, and the
	 * keys the editor has no name for; not the ones it keeps to itself. */
	Frame ();
	/* "Map" is also a menu's name: the heading is the second. */
	assert (TextCount ("Map") == 2 && TextCount ("Player start") == 1 && !TextCount ("Light"));
	assert (Field ("Level name", "Test map") && Field ("Sunlight", "200") && Field ("Ambient light", "0") && Field ("Sun direction", "0 -90 0") && Field ("Sky box", ""));
	assert (Field ("sounds", "4") && !FieldValue ("wad") && !FieldValue ("classname") && !TextCount ("walls.wad") && !TextCount ("worldspawn"));
	assert (Field ("Position", "0 0 32") && Field ("Facing", "90") && TextCount ("Add property") == 2);
	{
		/* In the order of the kind's list, the map before the player start. */
		int map_y, name_y, sun_y, other_y, start_y, facing_y;
		map_y = 0;
		for (int i = 0; i < text_count; ++i) if (!strcmp (texts[i], "Map") && text_at[i][1] > map_y) map_y = (int)text_at[i][1] + 3;
		assert (map_y > 100 && TextAt ("Level name", &x, &name_y) && TextAt ("Sunlight", &x, &sun_y) && TextAt ("sounds", &x, &other_y) &&
			TextAt ("Player start", &x, &start_y) && TextAt ("Facing", &x, &facing_y));
		assert (map_y < name_y && name_y < sun_y && sun_y < other_y && other_y < start_y && start_y < facing_y);
	}
	/* The map's properties are typed like any other. */
	EnterField ("Sunlight", "350"); Key (K_ENTER);
	assert (property_sets == 1 && !strcmp (property_set_key, "_sunlight") && !strcmp (property_set_value, "350") && Field ("Sunlight", "350"));
	EnterField ("Facing", "180"); Key (K_ENTER);
	assert (property_sets == 2 && !strcmp (EditorMap_GetProperty (p, "angle"), "180") && !EditorMap_GetProperty (w, "angle"));

	/* A light: its own properties, the map's gone. The colour has fields of its own. */
	PointSelect (NULL, 1); Frame ();
	assert (TextCount ("Light") == 1 && TextCount ("Map") == 1 && !TextCount ("Player start") && !FieldValue ("Level name"));
	assert (Field ("Intensity", "450") && Field ("Falloff", "1") && Field ("Attenuation", "0") && Field ("Spot cone", "40") && Field ("Reach", "") && Field ("Position", "288 96 32"));
	assert (Field ("Spot inner cone", "12") && Field ("custom_key", "hello") && !FieldValue ("_color") && !FieldValue ("softangle") && TextCount ("Add property") == 1);

	/* The property this was asked for: a new intensity, as typed and tidied. */
	property_sets = 0;
	EnterField ("Intensity", "600"); assert (!property_sets);
	Key (K_ENTER);
	assert (property_sets == 1 && !strcmp (property_set_key, "light") && !strcmp (property_set_value, "600") && !strcmp (EditorMap_GetProperty (l, "light"), "600"));
	assert (Field ("Intensity", "600"));
	EnterField ("Intensity", " 1e3 "); Key (K_ENTER); assert (property_sets == 2 && !strcmp (property_set_value, "1000") && Field ("Intensity", "1000"));
	/* What it cannot be is said, and the text stays to be mended. */
	EnterField ("Intensity", "bright"); Key (K_ENTER);
	assert (property_sets == 2 && !strcmp (EditorUI_GetStatus (), "Intensity is a number") && Field ("Intensity", "bright") && !strcmp (EditorMap_GetProperty (l, "light"), "1000"));
	EnterField ("Intensity", "750"); Key (K_ENTER); assert (property_sets == 3 && Field ("Intensity", "750"));
	EnterField ("Attenuation", "9"); Key (K_ENTER); assert (property_sets == 3 && !strcmp (EditorUI_GetStatus (), "Attenuation must be between 0 and 5"));
	EnterField ("Attenuation", "2"); Key (K_ENTER); assert (property_sets == 4 && !strcmp (EditorMap_GetProperty (l, "delay"), "2"));
	/* The default typed for what the entity does not say changes nothing;
	 * another value is set; an empty field takes it away again. */
	EnterField ("Falloff", "1"); Key (K_ENTER); assert (property_sets == 4 && !EditorMap_GetProperty (l, "wait"));
	EnterField ("Falloff", "2"); Key (K_ENTER); assert (property_sets == 5 && !strcmp (EditorMap_GetProperty (l, "wait"), "2") && Field ("Falloff", "2"));
	EnterField ("Falloff", "2.0"); Key (K_ENTER); assert (property_sets == 5); /* the same value */
	EnterField ("Falloff", ""); Key (K_ENTER);
	assert (property_sets == 6 && !strcmp (property_set_key, "wait") && !*property_set_value && !EditorMap_GetProperty (l, "wait") && Field ("Falloff", "1"));
	EnterField ("Reach", ""); Key (K_ENTER); assert (property_sets == 6); /* nothing typed for nothing there */
	EnterField ("Falloff", ""); Key (K_ENTER); assert (property_sets == 6 && Field ("Falloff", "1"));
	/* A map that spells a key the other way keeps its spelling. */
	EnterField ("Spot inner cone", "20"); Key (K_ENTER);
	assert (property_sets == 7 && !strcmp (property_set_key, "softangle") && !strcmp (EditorMap_GetProperty (l, "softangle"), "20") && !EditorMap_GetProperty (l, "_softangle"));
	/* Three numbers, however divided. */
	EnterField ("Spot direction", "90, -45, 0"); Key (K_ENTER); assert (property_sets == 8 && !strcmp (EditorMap_GetProperty (l, "mangle"), "90 -45 0"));
	EnterField ("Position", "300 100"); Key (K_ENTER); assert (property_sets == 8 && !strcmp (EditorUI_GetStatus (), "Position is three numbers"));
	EnterField ("Position", "300 100 48"); Key (K_ENTER); assert (property_sets == 9 && !strcmp (property_set_key, "origin") && !strcmp (property_set_value, "300 100 48"));
	/* A key the editor has no name for is text. */
	EnterField ("custom_key", "good bye"); Key (K_ENTER); assert (property_sets == 10 && !strcmp (EditorMap_GetProperty (l, "custom_key"), "good bye"));
	EnterField ("custom_key", "say \"hi\""); Key (K_ENTER);
	assert (property_sets == 10 && !strcmp (EditorUI_GetStatus (), "A property cannot have quotes or line breaks in it"));
	EnterField ("custom_key", ""); Key (K_ENTER); assert (property_sets == 11 && !EditorMap_GetProperty (l, "custom_key") && !FieldValue ("custom_key"));

	/* Adding one: its name, a space, its value. It is then a row like the rest. */
	EnterField ("Add property", "health 50"); Key (K_ENTER);
	assert (property_sets == 12 && !strcmp (property_set_key, "health") && !strcmp (property_set_value, "50") && Field ("health", "50") && Field ("Add property", ""));
	EnterField ("Add property", "  note   two words  "); Key (K_ENTER); assert (property_sets == 13 && !strcmp (EditorMap_GetProperty (l, "note"), "two words"));
	/* A name the editor knows goes by its rules, and to its own row. */
	EnterField ("Add property", "style 3"); Key (K_ENTER);
	assert (property_sets == 14 && Field ("Style", "3") && !FieldValue ("style") && Field ("Add property", "") && !EditorControls_WantsText ());
	EnterField ("Add property", "delay 7"); Key (K_ENTER); assert (property_sets == 14 && !strcmp (EditorUI_GetStatus (), "Attenuation must be between 0 and 5"));
	EnterField ("Add property", "lonely"); Key (K_ENTER); assert (property_sets == 14 && !strcmp (EditorUI_GetStatus (), "Type the property's name, a space, and its value") && Field ("Add property", "lonely"));
	EnterField ("Add property", "lonely   "); Key (K_ENTER); assert (property_sets == 14 && !strcmp (EditorUI_GetStatus (), "Type the property's name, a space, and its value"));
	EnterField ("Add property", "bad-name 1"); Key (K_ENTER); assert (property_sets == 14 && !strcmp (EditorUI_GetStatus (), "A property's name is letters, digits and underscores"));
	EnterField ("Add property", "classname monster_ogre"); Key (K_ENTER);
	assert (property_sets == 14 && !strcmp (EditorUI_GetStatus (), "That property is set elsewhere in the inspector") && !strcmp (EditorMap_GetProperty (l, "classname"), "light"));
	EnterField ("Add property", "_color 1 1 1"); Key (K_ENTER); assert (property_sets == 14 && !strcmp (EditorMap_GetProperty (l, "_color"), "1 0.5 0.25"));
	EnterField ("Add property", "");

	/* A document that refuses says why, or is given a reason. */
	EnterField ("Style", "13"); Key (K_ENTER); assert (property_sets == 14 && !strcmp (EditorUI_GetStatus (), "Style 13 is unlucky") && Field ("Style", "13"));
	session_status = "Ready"; reject_property = true;
	EnterField ("Style", "5"); Key (K_ENTER); assert (property_sets == 14 && !strcmp (EditorUI_GetStatus (), "Could not change the property"));
	reject_property = false;
	Key (K_ENTER); assert (property_sets == 15 && !strcmp (EditorMap_GetProperty (l, "style"), "5"));

	/* What is being typed for one entity is not given to another: selecting
	 * something else drops it. */
	EnterField ("Intensity", "999"); assert (EditorControls_WantsText ());
	PointSelect (NULL, -1); Frame (); assert (!EditorControls_WantsText ());
	Key (K_ENTER);
	assert (property_sets == 15 && !strcmp (EditorMap_GetProperty (l, "light"), "750") && !EditorMap_GetProperty (w, "light") && Field ("Ambient light", "0"));
	/* A heading is only a heading: there is no field beside it to type in. */
	ClickText ("Player start", 120); assert (!EditorControls_WantsText ());
	ClickText ("Facing", 120); assert (EditorControls_WantsText ());
	EditorControls_Cancel (); EditorControls_EscapeReleased ();
	/* A room shows the map's; a prop and several things at once, none. */
	Select (NULL, 0); Frame (); assert (Field ("Level name", "Test map") && Field ("Facing", "180"));
	prop_types[0] = 1; Frame (); assert (!FieldValue ("Level name") && !TextCount ("Add property"));
	prop_types[0] = 0; Select (NULL, -1);
	ClickAt (8, 8); CtrlClickAt (180, 12); assert (selection.count == 2); Frame (); assert (!FieldValue ("Level name") && !TextCount ("Add property"));
	Select (NULL, -1);
	/* Not in the middle of a drag. */
	Frame (); Press (8, 8); Mouse (mouse_x + 16, mouse_y);
	assert (!EditorUI_SetEntityProperty (0, "message", "Dragged") && property_sets == 15);
	assert (EditorUI_CancelGesture ()); Click (K_MOUSE1, false);
	assert (EditorUI_SetEntityProperty (0, "message", "Renamed") && property_sets == 16 && !EditorUI_SetEntityProperty (7, "message", "x") && !EditorUI_SetEntityProperty (0, "message", NULL));
	/* A document that shows its entities but cannot change them refuses. */
	api.entity_set_property = NULL; EditorUI_SetAdapter (&api); EditorUI_SetActive (true);
	assert (!EditorUI_SetEntityProperty (0, "message", "Fixed") && property_sets == 16);
	api.entity_set_property = FakeSetProperty;
	/* A document without entities to show has no list. */
	api.entity = NULL; EditorUI_SetAdapter (&api); EditorUI_SetActive (true); Frame ();
	assert (!TextCount ("Add property") && !FieldValue ("Level name") && !EditorUI_SetEntityProperty (0, "message", "x"));
	EditorMap_Free (&fake_entities);
}

/* The selected node's fields in the inspector, edited like an entity's
 * properties: each field it has, a row to set any other (adding its
 * component), a refusal with its reason, and one undo step a change. */
/* The node panels in the editor: the Hierarchy lists the node, selecting it
 * brings its cards to the docked Inspector, and a value typed in a card's
 * field is set through the node's checks as one undo step. */
static void ClickControl (ui_control_t *control)
{
	assert (control);
	const ui_rect_t r = UI_GetRect (control);
	Mouse ((int)(r.x + r.width * 0.5f), (int)(r.y + r.height * 0.5f)); Click (K_MOUSE1, true); Click (K_MOUSE1, false);
}
static void TypeInto (const char *key, int part, const char *value)
{
	Frame (); ClickControl (EditorNodePanels_FieldEdit (key, part)); Key (K_END);
	for (int i = 0; i < 24; ++i) Key (K_BACKSPACE);
	for (const char *c = value; *c; ++c) { const char one[2] = {*c, 0}; Type (one); }
}
static qboolean Shows (const char *key, int part, const char *value)
{
	Frame ();
	ui_control_t *edit = EditorNodePanels_FieldEdit (key, part);
	return edit && !strcmp (UI_GetText (edit), value);
}
static void TestNodeFields (void)
{
	Scene (true);
	editor_ui_adapter_t api = *EditorUI_Adapter ();
	api.entity = NULL; /* no map properties */
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (640, 360);
	EditorNodeUI_Init (); EditorNodeUI_Clear ();
	const float at[3] = {16, 0, 0};
	const editor_node_id_t id = EditorNodeUI_PlacePoint ("door", at, EDITOR_NODE_NONE);
	EditorNodeUI_HistoryClear ();
	EditorNodeInspector_Select (EDITOR_NODE_NONE); Frame ();
	/* in the Hierarchy; no cards; the dock on the map's tab, and no old node rows */
	assert (TextCount ("door") == 1 && TextCount ("Hierarchy") == 1 && !TextCount ("Transform") && !TextCount ("Set field"));
	/* a click on its row selects it, and the dock turns to its cards */
	ClickControl (EditorNodePanels_Row (id)); Frame ();
	assert (EditorNodeInspector_Selected () == id && TextCount ("Node") == 1 && TextCount ("Transform") == 1 && !TextCount ("Set field"));
	assert (Shows ("name", 0, "door") && Shows ("transform.origin", 0, "16") && Shows ("transform.origin", 1, "0") && Shows ("transform.angles", 2, "0"));
	/* a typed value, on Enter */
	TypeInto ("transform.origin", 0, "32"); Key (K_ENTER);
	assert (Shows ("transform.origin", 0, "32") && !strcmp (EditorUI_GetStatus (), "transform.origin set"));
	/* Escape gives up what was typed, and the editor keeps its keys afterwards */
	TypeInto ("transform.origin", 1, "999"); assert (EditorControls_WantsText ());
	assert (Escape ()); assert (!EditorControls_WantsText () && Shows ("transform.origin", 1, "0"));
	/* the Hinge preset: a PhysicsJoint, revolute, and an Interactable, one step */
	assert (EditorNodePanels_AddComponent ("Hinge")); Frame ();
	assert (TextCount ("Hinge Joint") == 1 && TextCount ("Interactable") == 1 && Shows ("joint.axis", 2, "1"));
	/* refused: the reason, nothing changed, the text kept to mend */
	TypeInto ("joint.mass", 0, "-1"); Key (K_ENTER);
	assert (!strcmp (EditorUI_GetStatus (), "joint.mass: a number, 0 or more"));
	{ ui_control_t *mass = EditorNodePanels_FieldEdit ("joint.mass", 0); assert (mass && !strcmp (UI_GetText (mass), "-1")); }
	assert (Escape ()); Frame ();
	const editor_comp_physics_joint_t *joint = EditorNode_GetComponent (EditorNode_Get (EditorNodeUI_Document (), id), EDITOR_COMP_PHYSICS_JOINT);
	assert (joint && joint->mass == 0 && joint->type == EDITOR_JOINT_REVOLUTE);
	/* each change was one step */
	editor_node_id_t undone = EDITOR_NODE_NONE;
	assert (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NODE && undone == id); Frame ();
	assert (!TextCount ("Hinge Joint") && Shows ("transform.origin", 0, "32"));
	assert (EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NODE); Frame ();
	assert (Shows ("transform.origin", 0, "16") && EditorNodeUI_HistoryPop (false, &undone) == EDITOR_HISTORY_NONE);
	/* a narrow window has no panels: the node's rows in the floating inspector instead */
	glwidth = 640; glheight = 480; Frame ();
	char heading[32]; q_snprintf (heading, sizeof (heading), "Node %u door", (unsigned)id);
	assert (!TextCount ("Hierarchy") && TextCount (heading) == 1 && Field ("Origin", "16 0 0") && TextCount ("Set field") == 1);
	glwidth = 1280; glheight = 720;
	EditorNodeUI_Clear (); Frame ();
	assert (!TextCount ("Set field") && !TextCount ("door"));
}

static void TestMerge (void)
{
	Scene (true);
	const editor_action_t *merge = EditorActions_Find ("edit.merge");
	assert (merge && !EditorActions_Enabled (merge));
	ClickAt (32, 32); assert (!EditorActions_Enabled (merge));
	CtrlClickAt (288, 16); assert (selection.count == 2 && !EditorActions_Enabled (merge)); /* a room and a light */
	CtrlClickAt (160, 32); assert (selection.count == 3 && !EditorActions_Enabled (merge));
	CtrlClickAt (288, 16); assert (selection.count == 2 && EditorActions_Enabled (merge));
	ResetCounters ();
	Click (K_CTRL, true); Key ('m'); Click (K_CTRL, false);
	assert (merges == 1 && !group_moves && !group_removes && !single_removes);
	/* A refusal that the document does not explain gets a message. */
	reject_merge = true; EditorActions_Run (merge);
	assert (merges == 1 && strstr (EditorUI_GetStatus (), "Merge rejected")); reject_merge = false;
	/* Not during a drag, in a tool that works on one sector, or in a brush map. */
	Press (160, 32); Mouse (mouse_x + 16, mouse_y); EditorActions_Run (merge); assert (merges == 1); Click (K_MOUSE1, false);
	assert (selection.count == 2 && EditorActions_Enabled (merge));
	sector_document = false; assert (!EditorActions_Enabled (merge)); sector_document = true;
	Key ('v'); assert (!EditorActions_Enabled (merge)); Key ('v');
	/* Undo can bring back several items. They stay selected in whole-sector
	 * editing, but a tool that works on one sector keeps the primary one. */
	ClickAt (32, 160); Click (K_CTRL, true); Key ('z'); Click (K_CTRL, false);
	assert (selection.count == 3 && Selected (NULL) == 1);
	ClickAt (32, 160); Key ('v'); Click (K_CTRL, true); Key ('z'); Click (K_CTRL, false);
	assert (selection.count == 1 && Selected (NULL) == 1); Key ('v');
	/* Nor is undo run in the middle of a drag. */
	session_actions = 0; Press (160, 32); Mouse (mouse_x + 16, mouse_y);
	Click (K_CTRL, true); Key ('z'); Click (K_CTRL, false); assert (!session_actions);
	Click (K_MOUSE1, false);
	/* Without the session's support there is nothing to run. */
	Scene (false); assert (!EditorActions_Enabled (EditorActions_Find ("edit.merge")));
	editor_ui_adapter_t api = *EditorUI_Adapter (); api.selection_count = SelectionCount; api.selection_item = SelectionItem; api.selection_set = SelectionSet;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (640, 360);
	ClickAt (32, 32); CtrlClickAt (160, 32); assert (selection.count == 2 && !EditorActions_Enabled (EditorActions_Find ("edit.merge")));
	/* A merge callback alone, with one selected item at a time, is no use either. */
	Scene (false); api = *EditorUI_Adapter (); api.selection_merge = SelectionMerge;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (640, 360);
	ClickAt (32, 32); assert (!EditorActions_Enabled (EditorActions_Find ("edit.merge")));
}

/* Make Referencable follows the selection in a sector map as well as a brush map.
 * It used to stay grey in a sector map no matter what was selected. */
static void TestReference (void)
{
	Scene (true);
	editor_ui_adapter_t api = *EditorUI_Adapter ();
	api.selection_reference = SelectionReference;
	EditorUI_SetActive (false); EditorUI_SetAdapter (&api); EditorUI_SetView (EDITOR_VIEW_TOP); EditorUI_SetActive (true); Mouse (640, 360);
	const editor_action_t *ref = EditorActions_Find ("edit.reference");
	assert (ref && !EditorActions_Enabled (ref));
	ClickAt (32, 32); assert (selection.count == 1 && EditorActions_Enabled (ref));
	CtrlClickAt (288, 16); assert (selection.count == 2 && !EditorActions_Enabled (ref)); /* a light as well */
	CtrlClickAt (288, 16); assert (selection.count == 1 && EditorActions_Enabled (ref));
	sector_document = false; assert (EditorActions_Enabled (ref));
	references = 0; EditorActions_Run (ref); assert (references == 1);
	Press (32, 32); Mouse (mouse_x + 16, mouse_y); assert (!EditorActions_Enabled (ref));
	EditorActions_Run (ref); assert (references == 1);
	Click (K_MOUSE1, false); assert (EditorActions_Enabled (ref));
	Select (NULL, -1); assert (!EditorActions_Enabled (ref));
	RightClick (32, 32); Draw (); assert (Drew ("Make Referencable")); Escape ();
}

/* A document that keeps one selected item works as it always has. */
static void TestWithoutASet (void)
{
	Scene (false);
	const editor_action_t *all = EditorActions_Find ("edit.select_all");
	assert (all && !EditorActions_Enabled (all));
	ClickAt (32, 32); assert (Selected (NULL) == 0);
	CtrlClickAt (160, 32); assert (selection.count == 1 && Selected (NULL) == 1);
	ResetCounters ();
	Press (160, 32); Mouse (mouse_x + 16, mouse_y); Click (K_MOUSE1, false); assert (single_moves == 1 && boxes[1].mins[0] == 144);
	Draw (); assert (BoxOutline (1, 0, 0, 111) == 4 && BoxOutline (0, 0, 0, 152) == 4 && !BoxOutline (0, 0, 0, 111));
	Key (K_DEL); assert (single_removes == 1);
	const editor_action_t *none = EditorActions_Find ("edit.select_none");
	assert (none && EditorActions_Enabled (none)); EditorActions_Run (none); assert (selection.count == 0 && !EditorActions_Enabled (none));
}

int main (void)
{
	TestBuildingASelection ();
	TestGroupDrag ();
	TestCommands ();
	TestHighlight ();
	TestPerspective ();
	TestTexturedView ();
	TestAlignment ();
	TestProperties ();
	TestNodeFields ();
	TestMaterialBrowser ();
	TestApplyMaterial ();
	TestGizmo ();
	TestHover ();
	TestContextMenu ();
	TestSelectionBox ();
	TestBoxTool ();
	TestMerge ();
	TestReference ();
	TestWithoutASet ();
	puts ("editor multiple selection tests passed");
	return 0;
}
