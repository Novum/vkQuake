/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The model editor. See model_editor.h and docs/model-editor.md. */
#include "quakedef.h"
#include "model_editor.h"
#include "q_ctype.h"
#include "ui_control.h"
#include "editor_ui.h"
#include "editor_model_preview.h"
#include "sv_character.h"
#include "mesh_edit.h"

qboolean R_DrawModelEditorAlias (cb_context_t *cbx, qmodel_t *model, aliashdr_t *header, int frame, int skin, const float angles[3], const float projection[16]);

/* Sizes of the screen's parts, in the interface's units (editor_ui.h: a unit is a pixel on a window 900 high). */
#define LIST_WIDE	210.0f
#define PANEL_WIDE	340.0f
#define STATUS_HIGH 24.0f
#define TEXT_EM		11.0f
#define SLOTS_MOST	8
#define NAMES_MOST	4096
#define PREVIEW_DIR "characters/.preview"
#define UNDO_MOST	32
/* A picture is a texture of the surface's own image file, which it shares with the model's skin: it costs no memory
 * of its own, so there are as many as a model has surfaces. */
#define PICTURES_MOST 512

/* A surface's picture, loaded for the shape being changed. */
typedef struct
{
	char		 shader[MESH_PATH];
	gltexture_t *texture; /* NULL for one there is no picture of */
	byte		*pixels;
	/* What its material says, as the material panel shows it: what the picture is multiplied by, how rough and how
	 * much metal it is, and the light it gives. `has` is a mark for each that the file says at all. */
	float colour[3], roughness, metalness, glow, glow_colour[3];
	int	  has;
} picture_t;
#define HAS_COLOUR	  1
#define HAS_ROUGHNESS 2
#define HAS_METALNESS 4
#define HAS_GLOW	  8

typedef struct
{
	char		  slot[CHARACTER_NAME];
	ui_control_t *row, *label, *name, *tint_row, *tint;
} slot_row_t;

static struct
{
	qboolean	  active;
	ui_context_t *ui;
	ui_theme_t	  theme;
	cb_context_t *cbx; /* while drawing */
	float		  scale;
	int			  mouse_x, mouse_y;
	qboolean	  shift;

	/* The screen's parts. */
	ui_control_t *list_panel, *filter, *list, *panel, *status;
	ui_control_t *title, *info, *frame_edit, *frame_name, *play, *skin_label, *floor, *bounds, *turn;
	ui_control_t *chr_box, *chr_name, *chr_skin, *chr_face, *chr_pose, *chr_file;
	slot_row_t	  slots[SLOTS_MOST];
	int			  slot_count;

	/* Every model the game has, and those the list shows. */
	char (*names)[MAX_QPATH];
	int	 name_count;
	char (*parts)[MAX_QPATH]; /* part meshes, without their ending: "parts/hair_bob" */
	int	 part_count;

	/* What is being looked at. `path` is what was opened; `shown` is the model drawn, which for a character being
	 * changed is a build of it as it is now. */
	char		path[MAX_QPATH], shown[MAX_QPATH];
	char		failed[MAX_QPATH]; /* one that would not load: it is not asked for again each frame */
	qmodel_t   *model;
	aliashdr_t *header;
	int			frame, frames, skin, skins;
	qboolean	playing;
	int			play_first, play_last;
	qboolean	play_loop;
	float		play_rate;
	double		play_began;

	/* The eye goes round a place: how far round and how high, and how far off. */
	float  yaw, pitch, distance, spin;
	vec3_t target;
	int	   drag; /* 0 none, 1 round, 2 across */
	float  view[4];
	double then;

	/* A character, if what was opened is one. */
	qboolean	 is_character, unsaved;
	character_t *character; /* allocated: it is not small */
	char		 character_path[MAX_QPATH]; /* without ending */
	int			 expression, motion;
	int			 revision;
	/* What the builds for looking at have written, to be taken away again. */
	char (*written)[MAX_OSPATH];
	int	 written_count, written_room;

	/* A model's shape being changed: the shape, what it was before each change, and how it is being changed. */
	qboolean	  editing, shape_unsaved, by_face, ctrl;
	mesh_t		  shape, undo[UNDO_MOST], redo[UNDO_MOST];
	int			  undo_count, redo_count;
	char		  shape_path[MAX_QPATH]; /* without its ending */
	int			  surface;				 /* the one things are added to */
	int			  axis;					 /* a move with the mouse is held to it: -1 for none */
	qboolean	  moving, moved;
	picture_t	  pictures[PICTURES_MOST];
	int			  picture_count;
	gltexture_t	 *surface_pictures[PICTURES_MOST];
	float		  surface_colours[PICTURES_MOST][3];
	char		  info_text[200]; /* what the line under the title says, before what is added about textures */
	ui_control_t *mat_colour, *mat_rough, *mat_metal, *mat_glow;
	ui_control_t *edit_start, *new_name, *edit_box, *edit_info, *edit_points, *edit_faces, *edit_surface, *edit_shader, *edit_move, *edit_scale, *edit_turn;
	ui_control_t *edit_joint, *edit_snap, *edit_slide, *edit_size, *edit_share, *view_box, *edit_where, *new_box;
	ui_control_t *edit_joints, *edit_joint_name, *edit_carry, *new_character, *chr_add_face, *chr_add_pose;
	qboolean	  by_joint; /* clicks choose a joint, and a drag moves it */
	int			  hover_kind, hover_surface, hover_index; /* what is under the pointer: 0 nothing, 1 a point, 2 a triangle, 3 a joint */
	int			  joint; /* the one points are given to */
	qboolean	  marquee; /* a box is being drawn with the pointer: what is in it is chosen when it is let go */
	int			  marquee_x, marquee_y;
} me;

static void ME_StopEditing (void);
static void ME_ShowShape (void);
static void ME_Rescan (void);
static int	 ME_UnderPointer (int *surface, int *index);
static void ME_PoseStep (ui_control_t *control, void *user);
static void ME_StartEditing (const char *fresh);
static void ME_Open (const char *path);
static void ME_NewModelButton (ui_control_t *control, void *user);

/* ---- drawing the interface ---- */

static float ME_Pixel (float units)
{
	return floorf (units * me.scale + 0.5f);
}
static void ME_Rect (void *user, ui_rect_t rect, ui_rect_t clip, ui_color_t color)
{
	if (!me.cbx) return;
	const float left = q_max (rect.x, clip.x), top = q_max (rect.y, clip.y);
	const float right = q_min (rect.x + rect.width, clip.x + clip.width), bottom = q_min (rect.y + rect.height, clip.y + clip.height);
	if (!(right > left) || !(bottom > top)) return;
	const float x0 = ME_Pixel (left), y0 = ME_Pixel (top), x1 = q_max (x0 + 1, ME_Pixel (right)), y1 = q_max (y0 + 1, ME_Pixel (bottom));
	Draw_FillRGBA (me.cbx, x0, y0, x1 - x0, y1 - y0, color.r, color.g, color.b, color.a);
}
static void ME_Text (void *user, float x, float y, const char *text, ui_rect_t clip, ui_color_t color)
{
	if (!me.cbx || !text) return;
	const float s = me.scale, pixels[4] = {clip.x * s, clip.y * s, clip.width * s, clip.height * s};
	Draw_UIText (me.cbx, x * s, y * s, TEXT_EM * s, text, pixels, color.r, color.g, color.b, color.a);
}
static float ME_TextWidth (void *user, const char *text, size_t length)
{
	return Draw_UITextWidth (text, length, TEXT_EM * me.scale) / me.scale;
}

static void ME_Say (const char *format, ...)
{
	char	text[256];
	va_list arguments;
	va_start (arguments, format);
	q_vsnprintf (text, sizeof (text), format, arguments);
	va_end (arguments);
	if (me.status) UI_SetText (me.status, text);
}

/* ---- what there is to open ---- */

static int ME_CompareNames (const void *a, const void *b)
{
	return q_strcasecmp ((const char *)a, (const char *)b);
}

static void ME_AddName (char (**names)[MAX_QPATH], int *count, const char *name)
{
	if (*count >= NAMES_MOST || strlen (name) >= MAX_QPATH) return;
	for (int i = 0; i < *count; ++i)
		if (!q_strcasecmp ((*names)[i], name)) return;
	q_strlcpy ((*names)[(*count)++], name, MAX_QPATH);
}

/* Every file of one kind in one of the game's folders: loose, and in its packs. `strip` leaves the ending off. */
static void ME_Scan (char (**names)[MAX_QPATH], int *count, const char *folder, const char *ending, qboolean strip)
{
	const size_t folder_length = strlen (folder), ending_length = strlen (ending);
	char		 name[MAX_OSPATH];
	for (searchpath_t *search = com_searchpaths; search; search = search->next)
	{
		if (search->pack)
		{
			for (int i = 0; i < search->pack->numfiles; ++i)
			{
				const char	*file = search->pack->files[i].name;
				const size_t length = strlen (file);
				if (length <= folder_length + 1 + ending_length + 1 || q_strncasecmp (file, folder, folder_length) || file[folder_length] != '/' ||
					strchr (file + folder_length + 1, '/') || file[length - ending_length - 1] != '.' || q_strcasecmp (file + length - ending_length, ending))
					continue;
				q_strlcpy (name, file, sizeof (name));
				if (strip) name[length - ending_length - 1] = 0;
				ME_AddName (names, count, name);
			}
			continue;
		}
		q_snprintf (name, sizeof (name), "%s/%s", search->filename, folder);
		for (findfile_t *find = Sys_FindFirst (name, ending); find; find = Sys_FindNext (find))
		{
			char path[MAX_OSPATH];
			if (find->attribs & FA_DIRECTORY) continue;
			if (q_snprintf (path, sizeof (path), "%s/%s", folder, find->name) >= (int)sizeof (path)) continue;
			if (strip)
			{
				char *dot = strrchr (path, '.');
				if (dot) *dot = 0;
			}
			ME_AddName (names, count, path);
		}
	}
}

static void ME_FillList (void)
{
	const char *filter = me.filter ? UI_GetText (me.filter) : "";
	int			selected = -1, shown = 0;
	UI_ListClear (me.list);
	for (int i = 0; i < me.name_count; ++i)
	{
		if (filter && filter[0] && !q_strcasestr (me.names[i], filter)) continue;
		UI_ListAdd (me.list, me.names[i]);
		if (!q_strcasecmp (me.names[i], me.path)) selected = shown;
		++shown;
	}
	UI_ListSelect (me.list, selected);
}

static void ME_Rescan (void)
{
	if (!me.names) me.names = calloc (NAMES_MOST, sizeof (*me.names));
	if (!me.parts) me.parts = calloc (NAMES_MOST, sizeof (*me.parts));
	if (!me.names || !me.parts) return;
	me.name_count = me.part_count = 0;
	static const char *const folders[] = {"characters", "progs", "models", "parts"};
	static const char *const endings[] = {"md5mesh", "mdx", "mdl", "md3", "obj"};
	for (size_t f = 0; f < countof (folders); ++f)
		for (size_t e = 0; e < countof (endings); ++e)
			ME_Scan (&me.names, &me.name_count, folders[f], endings[e], false);
	qsort (me.names, (size_t)me.name_count, sizeof (*me.names), ME_CompareNames);
	ME_Scan (&me.parts, &me.part_count, "parts", "md5mesh", true);
	qsort (me.parts, (size_t)me.part_count, sizeof (*me.parts), ME_CompareNames);
	ME_FillList ();
}

/* The slot a part's file is for: what its name begins with, as "hair" of "parts/hair_bob". */
static void ME_PartSlot (const char *part, char slot[CHARACTER_NAME])
{
	const char *name = strrchr (part, '/');
	name = name ? name + 1 : part;
	const size_t length = strcspn (name, "_");
	q_strlcpy (slot, name, q_min (length + 1, (size_t)CHARACTER_NAME));
}

/* ---- the eye ---- */

static void ME_Basis (vec3_t forward, vec3_t right, vec3_t up)
{
	const float cy = cosf (me.yaw), sy = sinf (me.yaw), cp = cosf (me.pitch), sp = sinf (me.pitch);
	forward[0] = cp * cy, forward[1] = cp * sy, forward[2] = -sp;
	right[0] = sy, right[1] = -cy, right[2] = 0;
	up[0] = cy * sp, up[1] = sy * sp, up[2] = cp;
}

static float ME_Focal (void)
{
	return 0.9f * me.view[3];
}

static void ME_Eye (vec3_t eye, vec3_t forward, vec3_t right, vec3_t up)
{
	ME_Basis (forward, right, up);
	VectorMA (me.target, -me.distance, forward, eye);
}

/* The whole of the model in view, from in front and a little above. */
static void ME_LookAtModel (void)
{
	vec3_t size = {32, 32, 32};
	me.target[0] = me.target[1] = me.target[2] = 0;
	float low[3], high[3];
	if (me.editing && Mesh_Bounds (&me.shape, low, high))
		for (int i = 0; i < 3; ++i)
		{
			me.target[i] = (low[i] + high[i]) * 0.5f;
			size[i] = high[i] - low[i];
		}
	else if (me.model)
		for (int i = 0; i < 3; ++i)
		{
			me.target[i] = (me.model->mins[i] + me.model->maxs[i]) * 0.5f;
			size[i] = me.model->maxs[i] - me.model->mins[i];
		}
	const float reach = sqrtf (DotProduct (size, size)) * 0.5f;
	me.distance = CLAMP (8.0f, reach * 2.4f, 8192.0f);
	me.yaw = (float)M_PI * 0.85f; /* from in front and a little to one side: a model faces along X */
	me.pitch = 0.12f;
}

static qboolean ME_InView (int x, int y)
{
	return x >= me.view[0] && x < me.view[0] + me.view[2] && y >= me.view[1] && y < me.view[1] + me.view[3];
}

/* ---- the model ---- */

static void ME_ShowFrame (void)
{
	char text[32];
	q_snprintf (text, sizeof (text), "%d", me.frame);
	if (me.frame_edit && UI_GetFocus (me.ui) != me.frame_edit) UI_SetText (me.frame_edit, text);
	if (me.frame_name)
	{
		const char *name = me.header && me.frame >= 0 && me.frame < me.header->numframes ? me.header->frames[me.frame].name : "";
		q_snprintf (text, sizeof (text), "of %d  %s", me.frames, name);
		UI_SetText (me.frame_name, text);
	}
}

static void ME_ShowSkin (void)
{
	char text[96];
	if (me.is_character && me.character && me.skin >= 0 && me.skin < me.character->expression_count)
		q_snprintf (text, sizeof (text), "%d of %d  %s", me.skin, me.skins, me.character->expressions[me.skin]);
	else
		q_snprintf (text, sizeof (text), "%d of %d", me.skin, me.skins);
	if (me.skin_label) UI_SetText (me.skin_label, text);
	if (me.chr_face && me.character) UI_SetText (me.chr_face, me.skin >= 0 && me.skin < me.character->expression_count ? me.character->expressions[me.skin] : "neutral");
}

/* The model is made ready to draw, each frame: it may have been loaded this frame, or let go. */
static void ME_Prepare (void)
{
	me.model = NULL;
	me.header = NULL;
	if (!me.shown[0] || !strcmp (me.shown, me.failed)) return;
	/* An .obj is not a model the engine loads: it is a shape to be changed, and saved as one. */
	const char *kind = strrchr (me.shown, '.');
	if (kind && !q_strcasecmp (kind, ".obj"))
	{
		q_strlcpy (me.failed, me.shown, sizeof (me.failed));
		return;
	}
	qmodel_t *model = Mod_ForName (me.shown, false);
	if (!model || model->type != mod_alias)
	{
		q_strlcpy (me.failed, me.shown, sizeof (me.failed));
		return;
	}
	/* The model of the kind its file is, whatever skins its surfaces have or lack: one without a picture is drawn without. */
	const char *ending = COM_FileGetExtension (model->name);
	aliashdr_t *header = (aliashdr_t *)model->extradata[!q_strcasecmp (ending, "mdl") ? PV_QUAKE1 : !q_strcasecmp (ending, "md3") ? PV_QUAKE3 : PV_MD5];
	if (!header)
	{
		q_strlcpy (me.failed, me.shown, sizeof (me.failed));
		return;
	}
	int skins = 1;
	for (const aliashdr_t *surface = header; surface; surface = surface->nextsurface)
	{
		if (surface->vertex_buffer == VK_NULL_HANDLE || surface->index_buffer == VK_NULL_HANDLE ||
			((surface->poseverttype == PV_MD5 || surface->poseverttype == PV_MD5_8) && surface->joints_set == VK_NULL_HANDLE))
			return;
		skins = q_max (skins, surface->numskins);
	}
	me.model = model;
	me.header = header;
	me.frames = q_max (header->numframes, 1);
	me.skins = skins;
	me.frame = CLAMP (0, me.frame, me.frames - 1);
	me.skin = CLAMP (0, me.skin, me.skins - 1);
}

/* The line under the title. What textures hold of memory is added to it while there are streamed ones (ModelEditor_Frame). */
static void ME_SetInfo (const char *text)
{
	q_strlcpy (me.info_text, text, sizeof (me.info_text));
	UI_SetText (me.info, text);
}

static void ME_ShowInfo (void)
{
	char text[160];
	if (!me.model || !me.header)
	{
		ME_SetInfo (me.shown[0] ? "This cannot be shown: it is not a model of triangles, or did not load." : "Choose a model from the list.");
		return;
	}
	int surfaces = 0, triangles = 0, vertices = 0;
	for (const aliashdr_t *surface = me.header; surface; surface = surface->nextsurface)
	{
		++surfaces;
		triangles += surface->numtris;
		vertices += surface->numverts_vbo;
	}
	/* An .mdx is drawn as an MD5 model is, and is known by what it keeps of its file */
	const char *kind = me.header->mdx ? "MDX" : me.header->poseverttype == PV_MD5 || me.header->poseverttype == PV_MD5_8 ? "MD5" : me.header->poseverttype == PV_QUAKE1 ? "MDL" : "MD3";
	(void)vertices;
	q_snprintf (text, sizeof (text), "%s: %d %s, %d triangles, %d frames", kind, surfaces, surfaces == 1 ? "surface" : "surfaces", triangles, me.frames);
	ME_SetInfo (text);
}

static void ME_StopPlaying (void)
{
	me.playing = false;
	if (me.play) UI_SetChecked (me.play, false);
}

static void ME_Play (int first, int last, float rate, qboolean loop)
{
	me.play_first = first;
	me.play_last = q_max (first, last);
	me.play_rate = rate > 0 ? rate : 10;
	me.play_loop = loop;
	me.play_began = realtime;
	me.playing = me.play_last > me.play_first;
	me.frame = first;
	if (me.play) UI_SetChecked (me.play, me.playing);
}

/* ---- a character ---- */

static bool ME_Write (void *user, const char *path, const void *data, size_t size)
{
	if (!SV_Character_Files ()->write (NULL, path, data, size)) return false;
	if (user) /* a build for looking at: note what it left, to take it away again */
	{
		if (me.written_count == me.written_room)
		{
			const int room = me.written_room ? me.written_room * 2 : 64;
			void	 *grown = realloc (me.written, (size_t)room * sizeof (*me.written));
			if (!grown) return true;
			me.written = grown;
			me.written_room = room;
		}
		q_snprintf (me.written[me.written_count++], MAX_OSPATH, "%s/%s", com_gamedir, path);
	}
	return true;
}

/* Takes away the files of builds for looking at, from one place in the list of them to another, and closes the list up. */
static void ME_ForgetPreviews (int from, int to)
{
	to = q_min (to, me.written_count);
	if (from >= to) return;
	for (int i = from; i < to; ++i)
		Sys_remove (me.written[i]);
	memmove (me.written + from, me.written + to, (size_t)(me.written_count - to) * sizeof (*me.written));
	me.written_count -= to - from;
}

static void ME_ShowCharacter (void);

/* The character as it is now is built under a name of its own and shown: the game's model of it is left as it was
 * until it is saved. */
static void ME_BuildPreview (void)
{
	if (!me.is_character || !me.character) return;
	const character_files_t files = {SV_Character_Files ()->read, SV_Character_Files ()->release, ME_Write, &me, Character_Tinted};
	const char			   *name = strrchr (me.character_path, '/');
	char					output[MAX_QPATH], error[256] = "";
	const int				before = me.written_count;
	q_snprintf (output, sizeof (output), PREVIEW_DIR "/%s_%d", name ? name + 1 : me.character_path, ++me.revision);
	if (!Character_Build (me.character, output, &files, error, sizeof (error)))
	{
		/* What is shown stays as it was; what the build that failed left behind goes. */
		ME_Say ("Not built: %s", error);
		ME_ForgetPreviews (before, me.written_count);
		return;
	}
	q_snprintf (me.shown, sizeof (me.shown), "%s.md5mesh", output);
	ME_ForgetPreviews (0, before); /* the build before this one is not looked at any more */
	ME_Say (me.unsaved ? "%s: changed, not saved" : "%s", me.character_path);
}

static void ME_CharacterChanged (void)
{
	me.unsaved = true;
	ME_BuildPreview ();
	ME_ShowCharacter ();
}

/* The parts there are for a slot, in the order of their names; and the one a character has in it, -1 for none. */
static int ME_SlotParts (const char *slot, int parts[], int most, const char *has, int *at)
{
	int count = 0;
	*at = -1;
	for (int i = 0; i < me.part_count && count < most; ++i)
	{
		char of[CHARACTER_NAME];
		ME_PartSlot (me.parts[i], of);
		if (strcmp (of, slot)) continue;
		if (has && !strcmp (me.parts[i], has)) *at = count;
		parts[count++] = i;
	}
	return count;
}

static void ME_ShowCharacter (void)
{
	UI_SetVisible (me.chr_box, me.is_character);
	if (!me.is_character || !me.character) return;
	char text[128];
	if (UI_GetFocus (me.ui) != me.chr_name) UI_SetText (me.chr_name, me.character->name);
	q_snprintf (text, sizeof (text), "%g %g %g", me.character->skin[0], me.character->skin[1], me.character->skin[2]);
	if (UI_GetFocus (me.ui) != me.chr_skin) UI_SetText (me.chr_skin, text);
	UI_SetText (me.chr_file, va ("%s.chr%s", me.character_path, me.unsaved ? "  (changed)" : ""));
	for (int i = 0; i < SLOTS_MOST; ++i)
	{
		slot_row_t			   *row = &me.slots[i];
		const qboolean			used = i < me.slot_count;
		const character_part_t *part = used ? Character_Part (me.character, row->slot) : NULL;
		UI_SetVisible (row->row, used);
		UI_SetVisible (row->tint_row, used && part);
		if (!used) continue;
		UI_SetText (row->label, row->slot);
		const char *name = part ? strrchr (part->mesh, '/') : NULL;
		UI_SetText (row->name, part ? (name ? name + 1 : part->mesh) : "(none)");
		if (part && UI_GetFocus (me.ui) != row->tint)
		{
			q_snprintf (text, sizeof (text), "%g %g %g", part->tint[0], part->tint[1], part->tint[2]);
			UI_SetText (row->tint, text);
		}
	}
	if (me.motion >= 0 && me.motion < me.character->motion_count)
		UI_SetText (me.chr_pose, va ("%s  (%s)", me.character->motions[me.motion].name, me.motion < me.character->own_motions ? "its own" : "the skeleton's"));
	else
		UI_SetText (me.chr_pose, "(none)");
	ME_ShowSkin ();
}

/* The slots a character can have parts in: those the parts' files are named for, and any it has besides. */
static void ME_FindSlots (void)
{
	me.slot_count = 0;
	for (int pass = 0; pass < 2; ++pass)
	{
		const int count = pass ? (me.character ? me.character->part_count : 0) : me.part_count;
		for (int i = 0; i < count && me.slot_count < SLOTS_MOST; ++i)
		{
			char slot[CHARACTER_NAME];
			if (pass)
				q_strlcpy (slot, me.character->parts[i].slot, sizeof (slot));
			else
				ME_PartSlot (me.parts[i], slot);
			qboolean known = false;
			for (int k = 0; k < me.slot_count; ++k)
				if (!strcmp (me.slots[k].slot, slot)) known = true;
			if (!known) q_strlcpy (me.slots[me.slot_count++].slot, slot, CHARACTER_NAME);
		}
	}
}

static void ME_Open (const char *path)
{
	if (!path || strlen (path) >= MAX_QPATH) return;
	if (me.editing && me.shape_unsaved)
	{
		ME_Say ("The shape has changes that are not saved: Save, or Leave without saving");
		ME_FillList ();
		return;
	}
	ME_StopEditing ();
	q_strlcpy (me.path, path, sizeof (me.path));
	q_strlcpy (me.shown, path, sizeof (me.shown));
	me.failed[0] = 0;
	me.frame = me.skin = 0;
	me.is_character = me.unsaved = false;
	me.motion = -1;
	ME_StopPlaying ();
	ME_ForgetPreviews (0, me.written_count);
	ME_Say ("%s", me.path);

	/* A model with a .chr beside it is a character: its parts can be changed. */
	const char *ending = strrchr (path, '.');
	if (ending && !q_strcasecmp (ending, ".md5mesh") && (size_t)(ending - path) < sizeof (me.character_path))
	{
		char error[256] = "";
		memcpy (me.character_path, path, (size_t)(ending - path));
		me.character_path[ending - path] = 0;
		if (!me.character) me.character = Mem_Alloc (sizeof (*me.character));
		if (Character_Load (me.character, me.character_path, SV_Character_Files (), error, sizeof (error)))
			me.is_character = true;
		else if (!strstr (error, "is not there"))
			ME_Say ("%s", error);
	}
	ME_Prepare ();
	ME_LookAtModel ();
	if (me.is_character)
	{
		ME_FindSlots ();
		const character_motion_t *idle = Character_Motion (me.character, "idle");
		if (idle)
		{
			me.motion = (int)(idle - me.character->motions);
			ME_Play (idle->first, idle->last, idle->rate, idle->loop);
		}
	}
	UI_SetText (me.title, me.path);
	ME_ShowInfo ();
	ME_ShowFrame ();
	ME_ShowSkin ();
	ME_ShowCharacter ();
	ME_ShowShape ();
	{
		const char *kind = strrchr (me.path, '.');
		if (kind && !q_strcasecmp (kind, ".obj")) ME_StartEditing (NULL);
	}
	/* The list shows it as the one chosen. */
	for (size_t i = 0; i < UI_ListCount (me.list); ++i)
		if (!q_strcasecmp (UI_ListItem (me.list, i), me.path)) UI_ListSelect (me.list, (int)i);
}

/* ---- what the controls do ---- */

static void ME_ListChosen (ui_control_t *control, void *user)
{
	const int chosen = UI_ListSelected (me.list);
	if (chosen >= 0 && q_strcasecmp (UI_ListItem (me.list, (size_t)chosen), me.path)) ME_Open (UI_ListItem (me.list, (size_t)chosen));
}
static void ME_FilterChanged (ui_control_t *control, void *user)
{
	ME_FillList ();
}

static void ME_FrameStep (ui_control_t *control, void *user)
{
	ME_StopPlaying ();
	me.frame = (me.frame + (int)(intptr_t)user + me.frames) % q_max (me.frames, 1);
	ME_ShowFrame ();
}
static void ME_FrameTyped (ui_control_t *control, void *user)
{
	ME_StopPlaying ();
	me.frame = CLAMP (0, atoi (UI_GetText (control)), q_max (me.frames, 1) - 1);
	UI_Focus (me.ui, NULL);
	ME_ShowFrame ();
}
static void ME_PlayToggled (ui_control_t *control, void *user)
{
	if (UI_IsChecked (control))
		ME_Play (0, me.frames - 1, 10, true);
	else
		me.playing = false;
}
static void ME_SkinStep (ui_control_t *control, void *user)
{
	me.skin = (me.skin + (int)(intptr_t)user + me.skins) % q_max (me.skins, 1);
	ME_ShowSkin ();
}
static void ME_Recentre (ui_control_t *control, void *user)
{
	ME_LookAtModel ();
}

static void ME_NameTyped (ui_control_t *control, void *user)
{
	if (!me.character) return;
	char name[CHARACTER_NAME];
	q_strlcpy (name, UI_GetText (control), sizeof (name));
	for (char *c = name; *c; ++c)
		if (*c == '"') *c = '\'';
	q_strlcpy (me.character->name, name, sizeof (me.character->name));
	me.unsaved = true;
	UI_Focus (me.ui, NULL);
	ME_ShowCharacter ();
}

static qboolean ME_Colour (const char *text, float colour[3])
{
	float read[3];
	if (sscanf (text, "%f %f %f", &read[0], &read[1], &read[2]) != 3) return false;
	for (int i = 0; i < 3; ++i)
		colour[i] = isfinite (read[i]) ? CLAMP (0.0f, read[i], 8.0f) : 1.0f;
	return true;
}
static void ME_SkinTyped (ui_control_t *control, void *user)
{
	if (me.character && ME_Colour (UI_GetText (control), me.character->skin))
	{
		UI_Focus (me.ui, NULL);
		ME_CharacterChanged ();
	}
	else
		ME_Say ("A colour is three numbers: red, green and blue, 1 for as painted");
}
static void ME_TintTyped (ui_control_t *control, void *user)
{
	slot_row_t		 *row = user;
	character_part_t *part = me.character ? Character_Part (me.character, row->slot) : NULL;
	if (part && ME_Colour (UI_GetText (control), part->tint))
	{
		UI_Focus (me.ui, NULL);
		ME_CharacterChanged ();
	}
	else
		ME_Say ("A colour is three numbers: red, green and blue, 1 for as painted");
}

/* The next part for a slot, or the one before: through none at all, then each there is. */
static void ME_SlotStep (ui_control_t *control, void *user)
{
	const int	step = (int)(intptr_t)user >= SLOTS_MOST ? 1 : -1;
	slot_row_t *row = &me.slots[(int)(intptr_t)user % SLOTS_MOST];
	if (!me.character) return;
	int						parts[256], at;
	const character_part_t *has = Character_Part (me.character, row->slot);
	const int				count = ME_SlotParts (row->slot, parts, 256, has ? has->mesh : NULL, &at);
	/* -1 is none; a part the slot has that is not among the files counts as none to step from. */
	int next = at + step;
	if (next < -1) next = count - 1;
	if (next >= count) next = -1;
	if (!Character_SetPart (me.character, row->slot, next < 0 ? NULL : me.parts[parts[next]]))
	{
		ME_Say ("There is no room for another part");
		return;
	}
	ME_CharacterChanged ();
}

static void ME_FaceStep (ui_control_t *control, void *user)
{
	if (!me.character) return;
	me.skin = (me.skin + (int)(intptr_t)user + me.character->expression_count) % me.character->expression_count;
	ME_ShowSkin ();
}

static void ME_FaceAdd (ui_control_t *control, void *user)
{
	if (!me.character) return;
	const char *name = UI_GetText (me.chr_add_face);
	if (!Character_AddExpression (me.character, name))
	{
		ME_Say ("An expression is one word of letters, digits and underscores that it has not got already: %s is not", name[0] ? name : "nothing");
		return;
	}
	me.skin = me.character->expression_count - 1;
	UI_SetText (me.chr_add_face, "");
	UI_Focus (me.ui, NULL);
	ME_CharacterChanged ();
	ME_Say ("%s added. A part shows it where it has a picture for it beside its own, as parts/head_round_skin.%s.png", me.character->expressions[me.skin],
			me.character->expressions[me.skin]);
}
static void ME_FaceRemove (ui_control_t *control, void *user)
{
	if (!me.character) return;
	if (!Character_RemoveExpression (me.character, me.skin))
	{
		ME_Say ("neutral is every character's: it cannot be taken away");
		return;
	}
	me.skin = q_min (me.skin, me.character->expression_count - 1);
	ME_CharacterChanged ();
}
static void ME_PoseAdd (ui_control_t *control, void *user)
{
	if (!me.character) return;
	character_motion_t motion;
	const char		  *written = UI_GetText (me.chr_add_pose);
	if (!Character_ParseMotion (written, &motion))
	{
		ME_Say ("A pose is a name and a frame, as lean 3; an animation a name, first and last frames, a rate and loop if it loops, as pace 20 31 8 loop");
		return;
	}
	/* The skeleton's animation is the model's: frames past its last are not there. */
	if (me.model && motion.last >= me.frames)
	{
		ME_Say ("The skeleton has %d frames, 0 to %d: %s goes to frame %d", me.frames, me.frames - 1, motion.name, motion.last);
		return;
	}
	if (!Character_AddMotion (me.character, &motion))
	{
		ME_Say ("%s is the name of one of its own already", motion.name);
		return;
	}
	UI_SetText (me.chr_add_pose, "");
	UI_Focus (me.ui, NULL);
	me.motion = (int)(Character_Motion (me.character, motion.name) - me.character->motions);
	ME_CharacterChanged ();
	ME_PoseStep (NULL, (void *)(intptr_t)0);
}
static void ME_PoseRemove (ui_control_t *control, void *user)
{
	if (!me.character) return;
	if (!Character_RemoveMotion (me.character, me.motion))
	{
		ME_Say ("Only the character's own poses and animations can be taken away here: the skeleton's are in its .poses file");
		return;
	}
	me.motion = q_min (me.motion, me.character->motion_count - 1);
	ME_CharacterChanged ();
}

static void ME_PoseStep (ui_control_t *control, void *user)
{
	if (!me.character || !me.character->motion_count) return;
	me.motion = (me.motion + (int)(intptr_t)user + me.character->motion_count) % me.character->motion_count;
	const character_motion_t *motion = &me.character->motions[me.motion];
	ME_StopPlaying ();
	if (motion->last > motion->first)
		ME_Play (motion->first, motion->last, motion->rate, motion->loop);
	else
		me.frame = motion->first;
	ME_ShowFrame ();
	ME_ShowCharacter ();
}

static void ME_Save (ui_control_t *control, void *user)
{
	if (!me.is_character || !me.character) return;
	char		 error[256] = "", path[MAX_QPATH];
	const size_t length = Character_Write (me.character, NULL, 0);
	char		*text = malloc (length + 1);
	if (!text) return;
	Character_Write (me.character, text, length + 1);
	q_snprintf (path, sizeof (path), "%s.chr", me.character_path);
	const character_files_t files = {SV_Character_Files ()->read, SV_Character_Files ()->release, ME_Write, NULL, Character_Tinted, SV_Character_Files ()->remove};
	if (!files.write (NULL, path, text, length))
		ME_Say ("%s could not be written", path);
	else if (!Character_Build (me.character, me.character_path, &files, error, sizeof (error)))
		ME_Say ("Saved, but not built: %s", error);
	else
	{
		me.unsaved = false;
		/* The game's own model of them is read again, and is what is looked at now. */
		q_snprintf (path, sizeof (path), "%s.md5mesh", me.character_path);
		Mod_Reload (path);
		q_strlcpy (me.shown, path, sizeof (me.shown));
		me.failed[0] = 0;
		ME_ForgetPreviews (0, me.written_count);
		ME_Say ("Saved and built %s", me.character_path);
	}
	free (text);
	ME_ShowCharacter ();
}

/* ---- a new character ---- */

/* Begins characters/<name>.chr: on the skeleton parts/human, with the first part there is for the head, the top and the
 * legs, and the faces the stand-in heads have; built, and opened. */
static void ME_NewCharacter (ui_control_t *control, void *user)
{
	/* A copy: the field is emptied before the name is done with. */
	char name[32], path[MAX_QPATH];
	q_strlcpy (name, UI_GetText (me.new_character), sizeof (name));
	size_t	 length = strlen (name);
	qboolean word = length > 0 && length < sizeof (name) - 1;
	for (size_t i = 0; word && i < length; ++i)
		word = q_isalnum (name[i]) || name[i] == '_';
	if (!word)
	{
		ME_Say ("A character's name is one word of letters, digits and underscores, as gardener");
		return;
	}
	q_snprintf (path, sizeof (path), "characters/%s.chr", name);
	if (COM_FileExists (path, NULL))
	{
		ME_Say ("There is a character called %s already: open characters/%s.md5mesh", name, name);
		return;
	}
	character_t *character = Mem_Alloc (sizeof (*character));
	Character_Clear (character);
	q_strlcpy (character->name, name, sizeof (character->name));
	q_strlcpy (character->skeleton, "parts/human", sizeof (character->skeleton));
	character->skin[0] = 0.92f, character->skin[1] = 0.76f, character->skin[2] = 0.66f;
	/* Parts painted pale, in colours to begin with: dark brown hair, a blue shirt or coat, grey trousers. */
	static const char *const slots[] = {"head", "hair", "top", "legs"};
	static const float		 tints[][3] = {{1, 1, 1}, {0.30f, 0.20f, 0.13f}, {0.45f, 0.55f, 0.75f}, {0.38f, 0.38f, 0.42f}};
	for (size_t k = 0; k < countof (slots); ++k)
		for (int i = 0; i < me.part_count; ++i)
		{
			char slot[CHARACTER_NAME];
			ME_PartSlot (me.parts[i], slot);
			if (!strcmp (slot, slots[k]) && !strstr (me.parts[i], "mask"))
			{
				Character_SetPart (character, slots[k], me.parts[i]);
				memcpy (Character_Part (character, slots[k])->tint, tints[k], sizeof (tints[k]));
				break;
			}
		}
	static const char *const faces[] = {"smile", "sad", "afraid", "angry"};
	for (size_t k = 0; k < countof (faces); ++k)
		Character_AddExpression (character, faces[k]);
	const size_t text_length = Character_Write (character, NULL, 0);
	char		*text = malloc (text_length + 1);
	char		 error[256] = "";
	qboolean	 made = false;
	if (text)
	{
		Character_Write (character, text, text_length + 1);
		char output[MAX_QPATH];
		q_snprintf (output, sizeof (output), "characters/%s", name);
		const character_files_t *files = SV_Character_Files ();
		made = files->write (NULL, path, text, text_length) && Character_Load (character, output, files, error, sizeof (error)) &&
			   Character_Build (character, output, files, error, sizeof (error));
		free (text);
	}
	Mem_Free (character);
	if (!made)
	{
		ME_Say ("%s was not made: %s", name, error[0] ? error : "it could not be written");
		return;
	}
	UI_SetText (me.new_character, "");
	UI_Focus (me.ui, NULL);
	ME_Rescan ();
	q_snprintf (path, sizeof (path), "characters/%s.md5mesh", name);
	ME_Open (path);
	ME_Say ("%s is begun: choose their parts and colours, and Save and build", name);
}

/* ---- changing a model's shape ---- */

static void ME_ForgetShapes (mesh_t *kept, int *count)
{
	for (int i = 0; i < *count; ++i)
		Mesh_Free (&kept[i]);
	*count = 0;
}

/* The shape as it is, kept to go back to, before it is changed. */
static void ME_Remember (void)
{
	if (me.undo_count == UNDO_MOST)
	{
		Mesh_Free (&me.undo[0]);
		memmove (me.undo, me.undo + 1, (UNDO_MOST - 1) * sizeof (*me.undo));
		--me.undo_count;
	}
	if (Mesh_Copy (&me.undo[me.undo_count], &me.shape)) ++me.undo_count;
	ME_ForgetShapes (me.redo, &me.redo_count);
	me.shape_unsaved = true;
}

static void ME_Back (mesh_t *from, int *from_count, mesh_t *to, int *to_count)
{
	if (!*from_count) return;
	if (*to_count == UNDO_MOST)
	{
		Mesh_Free (&to[0]);
		memmove (to, to + 1, (UNDO_MOST - 1) * sizeof (*to));
		--*to_count;
	}
	to[(*to_count)++] = me.shape;
	me.shape = from[--*from_count];
	me.shape_unsaved = true;
	me.surface = CLAMP (0, me.surface, q_max (me.shape.surface_count - 1, 0));
	ME_ShowShape ();
}

/* A surface's picture: loaded the first time it is asked for, on the main thread. */
/* What a surface's material file says of the four things the panel shows. */
static void ME_ReadMaterial (picture_t *picture)
{
	char path[MAX_QPATH];
	picture->colour[0] = picture->colour[1] = picture->colour[2] = 1;
	picture->roughness = 0.3f, picture->metalness = 0, picture->glow = 0;
	picture->glow_colour[0] = picture->glow_colour[1] = picture->glow_colour[2] = 1;
	picture->has = 0;
	q_snprintf (path, sizeof (path), "%s_00_00.openpbr", picture->shader);
	byte *text = COM_LoadFile (path, NULL);
	for (const char *line = (const char *)text; line && *line;)
	{
		float a, b, c;
		while (*line == ' ' || *line == '\t')
			++line;
		if (sscanf (line, "base_color %f %f %f", &a, &b, &c) == 3) picture->colour[0] = a, picture->colour[1] = b, picture->colour[2] = c, picture->has |= HAS_COLOUR;
		else if (sscanf (line, "specular_roughness %f", &a) == 1) picture->roughness = a, picture->has |= HAS_ROUGHNESS;
		else if (sscanf (line, "base_metalness %f", &a) == 1) picture->metalness = a, picture->has |= HAS_METALNESS;
		else if (sscanf (line, "emission_luminance %f", &a) == 1) picture->glow = a, picture->has |= HAS_GLOW;
		else if (sscanf (line, "emission_color %f %f %f", &a, &b, &c) == 3) picture->glow_colour[0] = a, picture->glow_colour[1] = b, picture->glow_colour[2] = c;
		const char *end = strchr (line, '\n');
		line = end ? end + 1 : NULL;
	}
	if (text) Mem_Free (text);
}

static picture_t *ME_PictureOf (const char *shader)
{
	for (int i = 0; shader[0] && i < me.picture_count; ++i)
		if (!strcmp (me.pictures[i].shader, shader)) return &me.pictures[i];
	return NULL;
}

static gltexture_t *ME_Picture (const char *shader)
{
	if (!shader[0]) return NULL;
	for (int i = 0; i < me.picture_count; ++i)
		if (!strcmp (me.pictures[i].shader, shader)) return me.pictures[i].texture;
	if (me.picture_count == PICTURES_MOST) return NULL;
	picture_t *picture = &me.pictures[me.picture_count++];
	memset (picture, 0, sizeof (*picture));
	q_strlcpy (picture->shader, shader, sizeof (picture->shader));
	ME_ReadMaterial (picture);
	char		   name[MAX_QPATH];
	int			   width = 0, height = 0;
	enum srcformat format = SRC_RGBA;
	static unsigned serial;
	char			texture_name[64];
	q_snprintf (texture_name, sizeof (texture_name), "model_editor_picture_%u", ++serial);
	q_snprintf (name, sizeof (name), "%s_00_00", shader);
	/* As the model's skin is loaded, so that it is the same image on the GPU and its mips come and go with how large
	 * the surface is drawn; the pixels are not kept here. An image that is no png, tga or jpg as it always was. */
	picture->texture = TexMgr_LoadImageFile (NULL, texture_name, name, 0, TEXPREF_ALPHA | TEXPREF_NOBRIGHT | TEXPREF_MIPMAP);
	if (!picture->texture) picture->texture = TexMgr_LoadImageFile (NULL, texture_name, shader, 0, TEXPREF_ALPHA | TEXPREF_NOBRIGHT | TEXPREF_MIPMAP);
	if (picture->texture) return picture->texture;
	picture->pixels = Image_LoadImage (name, &width, &height, &format, 0);
	if (!picture->pixels) picture->pixels = Image_LoadImage (shader, &width, &height, &format, 0);
	if (picture->pixels && format == SRC_RGBA)
		picture->texture = TexMgr_LoadImage (NULL, texture_name, width, height, SRC_RGBA, picture->pixels, "", (src_offset_t)picture->pixels, TEXPREF_ALPHA | TEXPREF_NOPICMIP);
	if (!picture->texture && picture->pixels)
	{
		Mem_Free (picture->pixels);
		picture->pixels = NULL;
	}
	return picture->texture;
}

static void ME_ForgetPictures (void)
{
	for (int i = 0; i < me.picture_count; ++i)
	{
		if (me.pictures[i].texture) TexMgr_FreeTexture (me.pictures[i].texture);
		if (me.pictures[i].pixels) Mem_Free (me.pictures[i].pixels);
	}
	me.picture_count = 0;
	memset (me.surface_pictures, 0, sizeof (me.surface_pictures));
}

static void ME_ShowShape (void)
{
	if (!me.edit_box) return;
	UI_SetVisible (me.edit_box, me.editing);
	UI_SetVisible (me.edit_start, !me.editing);
	UI_SetVisible (me.new_box, !me.editing);
	UI_SetVisible (me.view_box, !me.editing);
	if (!me.editing)
	{
		UI_SetText (me.title, me.path);
		return;
	}
	char text[160];
	q_snprintf (text, sizeof (text), "%s.md5mesh%s", me.shape_path, me.shape_unsaved ? "  (changed)" : "");
	UI_SetText (me.title, text);
	ME_SetInfo ("");
	q_snprintf (
		text, sizeof (text), "%d points, %d triangles; %d and %d chosen", Mesh_PointCount (&me.shape), Mesh_TriangleCount (&me.shape), Mesh_ChosenPoints (&me.shape),
		Mesh_ChosenTriangles (&me.shape));
	UI_SetText (me.edit_info, text);
	/* Where what is chosen is, and how much room it takes: the numbers a move or a scale is reckoned from. */
	float low[3] = {0, 0, 0}, high[3] = {0, 0, 0};
	qboolean any = false;
	for (int i = 0; i < me.shape.surface_count; ++i)
	{
		const mesh_surface_t *s = &me.shape.surfaces[i];
		for (int k = 0; k < s->triangle_count + s->point_count; ++k)
		{
			const qboolean triangle = k < s->triangle_count;
			if (triangle ? !s->triangles[k].chosen : !s->points[k - s->triangle_count].chosen) continue;
			for (int c = 0; c < (triangle ? 3 : 1); ++c)
			{
				const float *at = triangle ? s->points[s->triangles[k].points[c]].at : s->points[k - s->triangle_count].at;
				for (int a = 0; a < 3; ++a)
				{
					if (!any || at[a] < low[a]) low[a] = at[a];
					if (!any || at[a] > high[a]) high[a] = at[a];
				}
				any = true;
			}
		}
	}
	if (me.by_joint && me.joint < me.shape.joint_count)
	{
		const mesh_joint_t *joint = &me.shape.joints[me.joint];
		q_snprintf (text, sizeof (text), "%s at %.4g %.4g %.4g, from %s", joint->name, joint->at[0], joint->at[1], joint->at[2],
					joint->parent >= 0 ? me.shape.joints[joint->parent].name : "none");
	}
	else if (any)
		q_snprintf (
			text, sizeof (text), "at %.4g %.4g %.4g, %.4g by %.4g by %.4g", (low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, (low[2] + high[2]) * 0.5f, high[0] - low[0],
			high[1] - low[1], high[2] - low[2]);
	else
		q_strlcpy (text, me.axis < 0 ? "nothing chosen" : va ("nothing chosen; a drag is held to %c", 'X' + me.axis), sizeof (text));
	UI_SetText (me.edit_where, text);
	UI_SetChecked (me.edit_points, !me.by_face && !me.by_joint);
	UI_SetChecked (me.edit_faces, me.by_face && !me.by_joint);
	UI_SetChecked (me.edit_joints, me.by_joint);
	if (UI_GetFocus (me.ui) != me.edit_joint_name) UI_SetText (me.edit_joint_name, me.shape.joint_count ? me.shape.joints[me.joint].name : "");
	q_snprintf (text, sizeof (text), "%d of %d", me.shape.surface_count ? me.surface + 1 : 0, me.shape.surface_count);
	UI_SetText (me.edit_surface, text);
	if (UI_GetFocus (me.ui) != me.edit_shader) UI_SetText (me.edit_shader, me.surface < me.shape.surface_count ? me.shape.surfaces[me.surface].shader : "");
	const picture_t *material = me.surface < me.shape.surface_count ? ME_PictureOf (me.shape.surfaces[me.surface].shader) : NULL;
	if (UI_GetFocus (me.ui) != me.mat_colour)
		UI_SetText (me.mat_colour, material && (material->has & HAS_COLOUR) ? va ("%g %g %g", material->colour[0], material->colour[1], material->colour[2]) : "");
	if (UI_GetFocus (me.ui) != me.mat_rough) UI_SetText (me.mat_rough, material && (material->has & HAS_ROUGHNESS) ? va ("%g", material->roughness) : "");
	if (UI_GetFocus (me.ui) != me.mat_metal) UI_SetText (me.mat_metal, material && (material->has & HAS_METALNESS) ? va ("%g", material->metalness) : "");
	if (UI_GetFocus (me.ui) != me.mat_glow)
		UI_SetText (me.mat_glow, material && (material->has & HAS_GLOW) ?
									 (material->glow_colour[0] == 1 && material->glow_colour[1] == 1 && material->glow_colour[2] == 1 ?
										  va ("%g", material->glow) :
										  va ("%g %g %g %g", material->glow, material->glow_colour[0], material->glow_colour[1], material->glow_colour[2])) :
									 "");
	me.joint = CLAMP (0, me.joint, q_max (me.shape.joint_count - 1, 0));
	q_snprintf (text, sizeof (text), "%d of %d  %s", me.shape.joint_count ? me.joint + 1 : 0, me.shape.joint_count, me.shape.joint_count ? me.shape.joints[me.joint].name : "");
	UI_SetText (me.edit_joint, text);
}

static void ME_StopEditing (void)
{
	if (!me.editing) return;
	Mesh_Free (&me.shape);
	ME_ForgetShapes (me.undo, &me.undo_count);
	ME_ForgetShapes (me.redo, &me.redo_count);
	me.editing = me.moving = me.marquee = false;
	ME_ShowShape ();
}

/* Begins changing a shape: that of the model that is open, or, for a path given, a new one of one box. */
static void ME_StartEditing (const char *fresh)
{
	char error[200] = "";
	ME_StopEditing ();
	if (fresh)
	{
		const float low[3] = {-16, -16, 0}, high[3] = {16, 16, 32};
		/* A new model is not the character that happened to be open. */
		me.is_character = false;
		me.unsaved = false;
		q_strlcpy (me.shape_path, fresh, sizeof (me.shape_path));
		char shader[MAX_QPATH];
		q_snprintf (shader, sizeof (shader), "%s", fresh);
		if (!Mesh_New (&me.shape) || Mesh_AddSurface (&me.shape, shader) < 0 || !Mesh_AddBox (&me.shape, 0, low, high))
		{
			Mesh_Free (&me.shape);
			ME_Say ("There is no memory for a new model");
			return;
		}
		Mesh_ChooseNone (&me.shape);
		me.shape_unsaved = true;
		ME_Say ("A new model, %s: a box to begin with. Save writes %s.md5mesh", fresh, fresh);
	}
	else
	{
		const char	  *ending = strrchr (me.path, '.');
		const qboolean obj = ending && !q_strcasecmp (ending, ".obj");
		if (!ending || (q_strcasecmp (ending, ".md5mesh") && !obj))
		{
			ME_Say ("Only an MD5 model's shape, or an .obj's, can be changed here: this one can be looked at");
			return;
		}
		byte *text = COM_LoadFile (me.path, NULL);
		if (!text)
		{
			ME_Say ("%s could not be read", me.path);
			return;
		}
		char shader[MAX_QPATH];
		q_strlcpy (shader, me.path, q_min (sizeof (shader), (size_t)(ending - me.path) + 1));
		const bool read = obj ? Mesh_ReadOBJ (&me.shape, (const char *)text, shader, error, sizeof (error)) : Mesh_ReadMD5 (&me.shape, (const char *)text, error, sizeof (error));
		Mem_Free (text);
		if (!read)
		{
			ME_Say ("%s: %s", me.path, error);
			return;
		}
		memcpy (me.shape_path, me.path, (size_t)(ending - me.path));
		me.shape_path[ending - me.path] = 0;
		me.shape_unsaved = false;
		me.shape_unsaved = obj; /* there is no model of it yet */
		if (obj)
			ME_Say ("%s read: Save writes it as %s.md5mesh, which the game loads. Name the pictures of its surfaces", me.path, me.shape_path);
		else
			ME_Say (me.is_character ? "This model is built from parts: change the parts, in the parts folder, and build it again" : "%s: its shape can be changed", me.path);
	}
	me.editing = true;
	me.by_face = true;
	me.surface = 0;
	me.axis = -1;
	ME_StopPlaying ();
	UI_SetVisible (me.chr_box, false);
	ME_ShowShape ();
	/* The whole of it in view. */
	float low[3], high[3];
	if (Mesh_Bounds (&me.shape, low, high))
	{
		float size = 0;
		for (int i = 0; i < 3; ++i)
		{
			me.target[i] = (low[i] + high[i]) * 0.5f;
			size += (high[i] - low[i]) * (high[i] - low[i]);
		}
		me.distance = CLAMP (8.0f, sqrtf (size) * 1.2f, 8192.0f);
	}
}

static void ME_SaveShape (void)
{
	if (!me.editing) return;
	char   path[MAX_QPATH];
	size_t length = 0;
	char  *text = Mesh_WriteMD5 (&me.shape, &length);
	q_snprintf (path, sizeof (path), "%s.md5mesh", me.shape_path);
	if (!text || !SV_Character_Files ()->write (NULL, path, text, length))
	{
		ME_Say ("%s could not be written", path);
		free (text);
		return;
	}
	free (text);
	/* A model needs an animation beside it to be loaded: one that has none is given one of a single frame, in which
	 * it stands as it is. One that has an animation keeps it. */
	q_snprintf (path, sizeof (path), "%s.md5anim", me.shape_path);
	qboolean ours = false; /* one the editor wrote, of one frame: written again, so that it has the joints there are now */
	if (COM_FileExists (path, NULL))
	{
		byte *anim = COM_LoadFile (path, NULL);
		ours = anim && strstr ((const char *)anim, "commandline \"the model editor\"");
		if (anim) Mem_Free (anim);
	}
	if ((ours || !COM_FileExists (path, NULL)) && strncmp (me.shape_path, "parts/", 6))
	{
		text = Mesh_WriteMD5Anim (&me.shape, &length);
		if (text) SV_Character_Files ()->write (NULL, path, text, length);
		free (text);
	}
	me.shape_unsaved = false;
	/* Whatever has the model loaded, a level that is running among them, reads it again. */
	q_snprintf (path, sizeof (path), "%s.md5mesh", me.shape_path);
	me.failed[0] = 0;
	ME_Say (Mod_Reload (path) ? "Saved %s.md5mesh" : "Saved %s.md5mesh, but it would not load again as it is", me.shape_path);
	/* The list should offer what was just written, chosen, before Done. */
	q_strlcpy (me.path, path, sizeof (me.path));
	q_strlcpy (me.shown, path, sizeof (me.shown));
	ME_Rescan ();
	ME_ShowShape ();
}

/* The buttons and fields of the shape's controls. */
static void ME_EditStart (ui_control_t *control, void *user)
{
	ME_StartEditing (NULL);
}
/* The path a new model is written to: a name with its folder, no ending. */
static qboolean ME_NewModelName (const char *typed, char *name, size_t size)
{
	if (!typed || !typed[0] || strlen (typed) >= size || strpbrk (typed, " .\\:\"") ||
		strstr (typed, "..") || typed[0] == '/')
		return false;
	if (!strchr (typed, '/') && q_snprintf (name, size, "models/%s", typed) >= (int)size)
		return false;
	if (strchr (typed, '/')) q_strlcpy (name, typed, size);
	const size_t length = strlen (name);
	return length > 0 && name[length - 1] != '/' && !strstr (name, "//");
}
static void ME_EditNew (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	if (me.editing && me.shape_unsaved)
	{
		ME_Say ("The shape has changes that are not saved: Save, or Leave without saving");
		return;
	}
	char name[MAX_QPATH];
	if (!ME_NewModelName (UI_GetText (me.new_name), name, sizeof (name)))
	{
		ME_Say ("Give the new model a name with its folder, as models/crate: no blanks and no ending");
		return;
	}
	UI_Focus (me.ui, NULL);
	ME_StartEditing (name);
}
/* The list's button points at the field on the right, so the way to begin is
 * found even when the panel has been scrolled. */
static void ME_NewModelButton (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	if (me.editing) { ME_Say ("Save or Done before beginning another model"); return; }
	const char *typed = me.new_name ? UI_GetText (me.new_name) : "";
	if (typed[0]) { ME_EditNew (NULL, NULL); return; }
	if (me.new_name) UI_Focus (me.ui, me.new_name);
	ME_Say ("Type a name for the new model under New on the right, as models/crate, then press Begin");
}
static void ME_EditDone (ui_control_t *control, void *user)
{
	if (me.shape_unsaved && !user)
	{
		ME_Say ("The shape has changes that are not saved: Save, or Leave without saving");
		return;
	}
	ME_StopEditing ();
	ME_Rescan ();
	if (me.path[0])
		ME_Open (me.path);
	else
		ME_Say ("Choose a model from the list");
}
static void ME_EditSave (ui_control_t *control, void *user)
{
	ME_SaveShape ();
}
/* The shape as an .obj beside the model, for another program. */
static void ME_EditExport (ui_control_t *control, void *user)
{
	if (!me.editing) return;
	char   path[MAX_QPATH];
	size_t length = 0;
	char  *text = Mesh_WriteOBJ (&me.shape, &length);
	q_snprintf (path, sizeof (path), "%s.obj", me.shape_path);
	if (text && SV_Character_Files ()->write (NULL, path, text, length))
		ME_Say ("Wrote %s, up Y and the front -Z, as most programs read it. Its joints are not in it", path);
	else
		ME_Say ("%s could not be written", path);
	free (text);
}
/* How a click chooses: 0 points, 1 triangles, 2 joints. */
static void ME_EditMode (ui_control_t *control, void *user)
{
	me.by_joint = (intptr_t)user == 2;
	me.by_face = (intptr_t)user == 1;
	Mesh_ChooseNone (&me.shape);
	ME_ShowShape ();
}
static void ME_EditSurfaceStep (ui_control_t *control, void *user)
{
	if (!me.shape.surface_count) return;
	me.surface = (me.surface + (int)(intptr_t)user + me.shape.surface_count) % me.shape.surface_count;
	ME_ShowShape ();
}
static void ME_EditSurfaceNew (ui_control_t *control, void *user)
{
	ME_Remember ();
	const int added = Mesh_AddSurface (&me.shape, me.shape_path);
	if (added >= 0) me.surface = added;
	ME_Say ("A new surface: give it a picture, and add a box or a prism to it");
	ME_ShowShape ();
}
static void ME_EditShaderTyped (ui_control_t *control, void *user)
{
	const char *typed = UI_GetText (control);
	if (me.surface >= me.shape.surface_count || strlen (typed) >= MESH_PATH || strpbrk (typed, " \"\\") || strstr (typed, ".."))
	{
		ME_Say ("A picture is named by its path without an ending, as models/crate: the file is then models/crate_00_00.png");
		return;
	}
	ME_Remember ();
	q_strlcpy (me.shape.surfaces[me.surface].shader, typed, MESH_PATH);
	UI_Focus (me.ui, NULL);
	ME_ShowShape ();
}
/* What a button does to the shape: 0 a box, 1 a prism, 2 push out, 3 delete, 4 flip, 5 weld, 6 lay the picture, 7 choose all, 8 undo, 9 redo,
 * 10 a ball, 11 a square, 12 cut, 13 fill, 14 again in the same place, 15 again on the other side, 16 all that is joined, 17 come away, 18 to one
 * point, 19 held by the joint, 20 choose what the joint holds, 21 choose nothing, 22 inset, 23 smooth. */
static void ME_EditDo (ui_control_t *control, void *user)
{
	if (!me.editing) return;
	const int what = (int)(intptr_t)user;
	float	  middle[3] = {0, 0, 0};
	if (what == 8)
	{
		ME_Back (me.undo, &me.undo_count, me.redo, &me.redo_count);
		return;
	}
	if (what == 9)
	{
		ME_Back (me.redo, &me.redo_count, me.undo, &me.undo_count);
		return;
	}
	/* Choosing changes nothing that needs going back to. */
	if (what == 7 || what == 16 || what == 20 || what == 21)
	{
		if (what == 7) Mesh_ChooseAll (&me.shape, me.by_face);
		if (what == 16) Mesh_ChooseLinked (&me.shape, me.by_face);
		if (what == 20) Mesh_ChooseHeld (&me.shape, me.joint, me.by_face);
		if (what == 21) Mesh_ChooseNone (&me.shape);
		ME_ShowShape ();
		return;
	}
	ME_Remember ();
	switch (what)
	{
	case 0:
	case 1:
	case 10:
	case 11:
		if (!me.shape.surface_count) me.surface = q_max (Mesh_AddSurface (&me.shape, me.shape_path), 0);
		if (what == 0)
		{
			const float low[3] = {me.target[0] - 8, me.target[1] - 8, me.target[2] - 8}, high[3] = {me.target[0] + 8, me.target[1] + 8, me.target[2] + 8};
			Mesh_AddBox (&me.shape, me.surface, low, high);
		}
		else if (what == 1)
		{
			const float base[3] = {me.target[0], me.target[1], me.target[2] - 8};
			Mesh_AddCylinder (&me.shape, me.surface, base, 8, 16, 12);
		}
		else if (what == 10)
			Mesh_AddBall (&me.shape, me.surface, me.target, 8, 8, 12);
		else
			Mesh_AddPlane (&me.shape, me.surface, me.target, 16);
		me.by_face = true;
		ME_Say ("Added where the eye is looking, and chosen: drag it to where it goes");
		break;
	case 12:
		ME_Say ("%d sides were cut in two", Mesh_Cut (&me.shape));
		break;
	case 22:
	{
		/* Pushed out by nothing, and the cap drawn in toward its middle: a ring of triangles about a smaller copy. */
		float middle[3];
		const float inward[3] = {0.7f, 0.7f, 0.7f};
		if (!Mesh_Extrude (&me.shape, 0) || !Mesh_ChosenMiddle (&me.shape, middle))
		{
			ME_Say ("Choose the triangles to set a smaller copy into first");
			break;
		}
		Mesh_Scale (&me.shape, middle, inward);
		ME_Say ("Set in, and the inner triangles chosen: push them out or in, or scale them");
		break;
	}
	case 23:
		Mesh_Smooth (&me.shape, 0.5f, 1);
		ME_Say ("Smoothed: again for more");
		break;
	case 13:
	{
		vec3_t eye, forward, right, up;
		ME_Eye (eye, forward, right, up);
		const int made = Mesh_Fill (&me.shape, eye);
		ME_Say (made ? "%d triangles were made between the chosen points, facing the eye" : "Choose three points or more of one surface to make triangles between", made);
		break;
	}
	case 14:
		ME_Say ("%d triangles again, in the same place and chosen: drag them away", Mesh_Duplicate (&me.shape));
		break;
	case 15:
		/* Across the plane the axis a drag is held to stands on; left and right, if it is held to none. */
		ME_Say ("%d triangles again on the other side", Mesh_Mirror (&me.shape, me.axis >= 0 ? me.axis : 1));
		break;
	case 17:
		ME_Say ("%d points were made, for the chosen triangles to come away on", Mesh_Detach (&me.shape));
		break;
	case 18:
		ME_Say ("%d points went into another", Mesh_Collapse (&me.shape));
		break;
	case 19:
		Mesh_Hold (&me.shape, me.joint);
		ME_Say ("What is chosen is held by %s alone", me.shape.joint_count ? me.shape.joints[me.joint].name : "nothing");
		break;
	case 2:
		if (!Mesh_Extrude (&me.shape, 8))
			ME_Say ("Choose the triangles to push out first");
		else
			ME_Say ("Pushed out by 8, and chosen: drag it, or type how far to move it");
		break;
	case 3:
		Mesh_Delete (&me.shape);
		break;
	case 4:
		Mesh_Flip (&me.shape);
		break;
	case 5:
		ME_Say ("%d points were made one with another", Mesh_Weld (&me.shape, 0.05f));
		break;
	case 6:
		if (Mesh_ChosenMiddle (&me.shape, middle)) Mesh_ProjectUV (&me.shape, 64);
		break;
	default:
		break;
	}
	ME_ShowShape ();
}

static qboolean ME_ThreeNumbers (const char *text, float numbers[3])
{
	const int read = sscanf (text, "%f %f %f", &numbers[0], &numbers[1], &numbers[2]);
	if (read == 1) numbers[1] = numbers[2] = numbers[0];
	return (read == 1 || read == 3) && isfinite (numbers[0]) && isfinite (numbers[1]) && isfinite (numbers[2]);
}
static void ME_EditMoveTyped (ui_control_t *control, void *user)
{
	float by[3];
	if (sscanf (UI_GetText (control), "%f %f %f", &by[0], &by[1], &by[2]) != 3)
	{
		ME_Say ("Move by three numbers: forward, to the left, and up");
		return;
	}
	ME_Remember ();
	Mesh_Move (&me.shape, by);
	ME_ShowShape ();
}
static void ME_EditScaleTyped (ui_control_t *control, void *user)
{
	float by[3], middle[3];
	if (!ME_ThreeNumbers (UI_GetText (control), by) || !Mesh_ChosenMiddle (&me.shape, middle))
	{
		ME_Say ("Scale by one number, or three, with something chosen: 2 is twice the size, about the middle of what is chosen");
		return;
	}
	ME_Remember ();
	Mesh_Scale (&me.shape, middle, by);
	ME_ShowShape ();
}
static void ME_EditSnapTyped (ui_control_t *control, void *user)
{
	const float grid = (float)atof (UI_GetText (control));
	if (!(grid > 0) || !isfinite (grid))
	{
		ME_Say ("Snap to a grid of so many units: 1, or 4, or 0.5");
		return;
	}
	ME_Remember ();
	Mesh_Snap (&me.shape, grid);
	ME_ShowShape ();
}
static void ME_EditSlideTyped (ui_control_t *control, void *user)
{
	float by[2];
	if (sscanf (UI_GetText (control), "%f %f", &by[0], &by[1]) != 2 || !isfinite (by[0]) || !isfinite (by[1]))
	{
		ME_Say ("Slide the picture by two numbers, across and down: 1 is the picture's whole width");
		return;
	}
	ME_Remember ();
	Mesh_SlidePicture (&me.shape, by);
}
static void ME_EditSizeTyped (ui_control_t *control, void *user)
{
	float by[2];
	const int read = sscanf (UI_GetText (control), "%f %f", &by[0], &by[1]);
	if (read == 1) by[1] = by[0];
	if (read < 1 || !isfinite (by[0]) || !isfinite (by[1]) || by[0] == 0 || by[1] == 0)
	{
		ME_Say ("Size the picture by one number or two: 2 has it repeat twice as often on what is chosen");
		return;
	}
	ME_Remember ();
	Mesh_ScalePicture (&me.shape, by);
}
static void ME_EditShareTyped (ui_control_t *control, void *user)
{
	const float share = (float)atof (UI_GetText (control));
	if (!(share > 0) || share > 1 || !me.shape.joint_count)
	{
		ME_Say ("A share is more than 0 and no more than 1: 0.5 has the joint hold what is chosen for half");
		return;
	}
	ME_Remember ();
	Mesh_HoldShare (&me.shape, me.joint, share);
	ME_Say ("What is chosen is held by %s for %g, and by what held it for the rest", me.shape.joints[me.joint].name, share);
}
static void ME_EditJointAdd (ui_control_t *control, void *user)
{
	if (!me.editing || !me.shape.joint_count) return;
	float at[3];
	if (!Mesh_ChosenMiddle (&me.shape, at))
	{
		VectorCopy (me.shape.joints[me.joint].at, at);
		at[2] += 8;
	}
	ME_Remember ();
	const int added = Mesh_AddJoint (&me.shape, NULL, me.joint, at);
	if (added < 0)
	{
		ME_Say ("There is no room for another joint");
		return;
	}
	me.joint = added;
	ME_Say ("%s hangs from %s. Name it, drag it in Joints (3), and give it what it is to hold", me.shape.joints[added].name, me.shape.joints[me.shape.joints[added].parent].name);
	ME_ShowShape ();
}
static void ME_EditJointRemove (ui_control_t *control, void *user)
{
	if (!me.editing || me.joint >= me.shape.joint_count) return;
	char name[MESH_NAME];
	q_strlcpy (name, me.shape.joints[me.joint].name, sizeof (name));
	const int parent = me.shape.joints[me.joint].parent;
	if (parent < 0)
	{
		ME_Say ("%s hangs from no joint: it cannot be taken away", name);
		return;
	}
	ME_Remember ();
	Mesh_RemoveJoint (&me.shape, me.joint);
	me.joint = parent;
	ME_Say ("%s is gone: what it held, %s holds", name, me.shape.joints[parent].name);
	ME_ShowShape ();
}
static void ME_EditJointNameTyped (ui_control_t *control, void *user)
{
	if (!me.editing || me.joint >= me.shape.joint_count) return;
	const char *typed = UI_GetText (control);
	if (!strcmp (typed, me.shape.joints[me.joint].name))
	{
		UI_Focus (me.ui, NULL);
		return;
	}
	mesh_t before;
	if (!Mesh_Copy (&before, &me.shape)) return;
	if (!Mesh_RenameJoint (&me.shape, me.joint, typed))
	{
		Mesh_Free (&before);
		ME_Say ("A joint's name is letters, digits and underscores, and no other joint's: %s is not one", typed);
		return;
	}
	/* Kept to go back to, as a change made by the name is. */
	const mesh_t renamed = me.shape;
	me.shape = before;
	ME_Remember ();
	Mesh_Free (&me.shape);
	me.shape = renamed;
	UI_Focus (me.ui, NULL);
	ME_ShowShape ();
}

static void ME_EditJointStep (ui_control_t *control, void *user)
{
	if (!me.shape.joint_count) return;
	me.joint = (me.joint + (int)(intptr_t)user + me.shape.joint_count) % me.shape.joint_count;
	ME_ShowShape ();
}

/* A line of a material file put in place of the one of that name, or added; or, for NULL, taken away. */
static char *ME_MaterialLine (const char *text, const char *key, const char *line)
{
	const size_t length = (text ? strlen (text) : 0) + (line ? strlen (line) : 0) + 4, key_length = strlen (key);
	char		*out = malloc (length + 1), *to = out;
	if (!out) return NULL;
	qboolean put = false;
	for (const char *at = text; at && *at;)
	{
		const char	*end = strchr (at, '\n');
		const size_t size = end ? (size_t)(end - at) : strlen (at);
		const char	*word = at;
		while (word < at + size && (*word == ' ' || *word == '\t'))
			++word;
		if (!strncmp (word, key, key_length) && (word[key_length] == ' ' || word[key_length] == '\t'))
		{
			if (line && !put) to += sprintf (to, "%s\n", line);
			put = true;
		}
		else if (size)
		{
			memcpy (to, at, size);
			to += size;
			*to++ = '\n';
		}
		at = end ? end + 1 : NULL;
	}
	if (line && !put) to += sprintf (to, "%s\n", line);
	*to = 0;
	return out;
}

/* A field of the material panel entered: the surface's material file is written, and read again by the engine. */
static void ME_MaterialTyped (ui_control_t *control, void *user)
{
	if (!me.editing || me.surface >= me.shape.surface_count) return;
	const char *shader = me.shape.surfaces[me.surface].shader, *typed = UI_GetText (control);
	const int	which = (int)(intptr_t)user;
	float		v[4];
	const int	read = typed[0] ? sscanf (typed, "%f %f %f %f", &v[0], &v[1], &v[2], &v[3]) : 0;
	char		line[128] = "", glow_colour[128] = "";
	const char *key = which == HAS_COLOUR ? "base_color" : which == HAS_ROUGHNESS ? "specular_roughness" : which == HAS_METALNESS ? "base_metalness" : "emission_luminance";
	qboolean	good = true;
	for (int i = 0; i < read; ++i)
		good = good && isfinite (v[i]) && v[i] >= 0;
	if (typed[0] && good)
	{
		if (which == HAS_COLOUR && read == 3)
			q_snprintf (line, sizeof (line), "base_color %g %g %g", v[0], v[1], v[2]);
		else if ((which == HAS_ROUGHNESS || which == HAS_METALNESS) && read == 1 && v[0] <= 1)
			q_snprintf (line, sizeof (line), "%s %g", key, v[0]);
		else if (which == HAS_GLOW && (read == 1 || read == 4))
		{
			q_snprintf (line, sizeof (line), "emission_luminance %g", v[0]);
			q_snprintf (glow_colour, sizeof (glow_colour), "emission_color %g %g %g", read == 4 ? v[1] : 1.0, read == 4 ? v[2] : 1.0, read == 4 ? v[3] : 1.0);
		}
		else
			good = false;
	}
	if (!good)
	{
		ME_Say ("Not understood: a colour is three numbers, rough and metal one from 0 to 1, glow one, or four with its colour");
		return;
	}
	char path[MAX_QPATH];
	q_snprintf (path, sizeof (path), "%s_00_00.openpbr", shader);
	byte *old = COM_LoadFile (path, NULL);
	char *text = ME_MaterialLine ((const char *)old, key, line[0] ? line : NULL);
	if (old) Mem_Free (old);
	if (text && which == HAS_GLOW)
	{
		char *more = ME_MaterialLine (text, "emission_color", glow_colour[0] ? glow_colour : NULL);
		free (text);
		text = more;
	}
	if (!text || !SV_Character_Files ()->write (NULL, path, text, strlen (text)))
		ME_Say ("%s could not be written", path);
	else
	{
		picture_t *picture = ME_PictureOf (shader);
		if (picture) ME_ReadMaterial (picture);
		/* The engine reads its materials again: a level running behind the screen, with r_openpbr 1, shows it. */
		Cbuf_AddText ("openpbr_reload\n");
		ME_Say ("Wrote %s", path);
	}
	free (text);
	UI_Focus (me.ui, NULL);
}

static void ME_EditTurnTyped (ui_control_t *control, void *user)
{
	char  axis = 0;
	float degrees = 0, middle[3];
	if (sscanf (UI_GetText (control), " %c %f", &axis, &degrees) != 2 || !strchr ("xyzXYZ", axis) || !isfinite (degrees) || !Mesh_ChosenMiddle (&me.shape, middle))
	{
		ME_Say ("Turn by an axis and degrees, with something chosen: z 90 is a quarter turn about the upright");
		return;
	}
	ME_Remember ();
	Mesh_Turn (&me.shape, middle, (axis | 32) - 'x', degrees);
	ME_ShowShape ();
}

/* ---- the screen ---- */

static ui_control_t *ME_Row (ui_control_t *parent, const char *label, float label_wide)
{
	ui_control_t *row = UI_Add (parent, UI_HBOX, "");
	UI_SetSpacing (row, 4);
	if (label)
	{
		ui_control_t *name = UI_Add (row, UI_LABEL, label);
		UI_SetMinSize (name, label_wide, 0);
	}
	return row;
}

/* A thin line between one group of controls and the next. */
static void ME_Rule (ui_control_t *parent)
{
	ui_control_t *rule = UI_Add (parent, UI_PANEL, "");
	UI_SetMinSize (rule, 0, 1);
	UI_SetExpand (rule, true, false);
}

static ui_control_t *ME_Button (ui_control_t *parent, const char *text, ui_action_fn action, intptr_t user, const char *tip)
{
	ui_control_t *button = UI_Add (parent, UI_BUTTON, text);
	UI_SetAction (button, action, (void *)user);
	if (tip) UI_SetTooltip (button, tip);
	return button;
}

static ui_control_t *ME_Edit (ui_control_t *parent, ui_action_fn entered, void *user, const char *tip)
{
	ui_control_t *edit = UI_Add (parent, UI_LINE_EDIT, "");
	UI_SetExpand (edit, true, false);
	UI_SetMinSize (edit, 40, 0);
	UI_SetAction (edit, entered, user);
	if (tip) UI_SetTooltip (edit, tip);
	return edit;
}

static void ME_Create (void)
{
	static const ui_renderer_t renderer = {ME_Rect, ME_Text, ME_TextWidth, NULL};
	me.theme = UI_DefaultTheme ();
	me.theme.line_height = ceilf (Draw_UILineHeight (TEXT_EM * me.scale) / me.scale);
	me.ui = UI_Create (&me.theme, &renderer, NULL);
	ui_control_t *root = UI_Root (me.ui);

	/* On the left, what there is to open. */
	me.list_panel = UI_Add (root, UI_PANEL, "");
	UI_SetMouseFilter (me.list_panel, UI_MOUSE_STOP);
	ui_control_t *left = UI_Add (me.list_panel, UI_VBOX, "");
	UI_SetRect (left, (ui_edges_t){0, 0, 1, 1}, (ui_edges_t){6, 6, -6, -6});
	UI_SetSpacing (left, 4);
	UI_Add (left, UI_LABEL, "Models");
	me.filter = UI_Add (left, UI_LINE_EDIT, "");
	UI_SetTooltip (me.filter, "Type part of a name to show only the models that have it");
	UI_SetChanged (me.filter, ME_FilterChanged, NULL);
	me.list = UI_Add (left, UI_LIST, "");
	UI_SetExpand (me.list, true, true);
	ME_Button (left, "New model", ME_NewModelButton, 0, "Type a name for the new model under New on the right, then Begin");
	UI_SetChanged (me.list, ME_ListChosen, NULL);
	UI_SetAction (me.list, ME_ListChosen, NULL);

	/* On the right, what is known of the one that is open, and what can be done with it. */
	me.panel = UI_Add (root, UI_SCROLL, "");
	UI_SetMouseFilter (me.panel, UI_MOUSE_STOP);
	UI_SetClipChildren (me.panel, true);
	ui_control_t *right = UI_Add (me.panel, UI_VBOX, "");
	UI_SetRect (right, (ui_edges_t){0, 0, 1, 0}, (ui_edges_t){8, 6, -14, 1500});
	UI_SetSpacing (right, 5);
	me.title = UI_Add (right, UI_LABEL, "");
	me.info = UI_Add (right, UI_LABEL, "");
	ME_Rule (right);

	/* Beginnings come before the details of an open model, so a new one is
	 * never below the fold. */
	me.new_box = UI_Add (right, UI_VBOX, "");
	UI_SetSpacing (me.new_box, 5);
	ui_control_t *row = ME_Row (me.new_box, "New", 44);
	me.new_name = ME_Edit (row, ME_EditNew, NULL, "A name for a new model with its folder, as models/crate; then Enter");
	ME_Button (row, "Begin", ME_EditNew, 0, "Begins a new model as a box");
	row = ME_Row (me.new_box, "Person", 44);
	me.new_character = ME_Edit (row, ME_NewCharacter, NULL, "A name for a new character, one word, as gardener; then Enter");
	ME_Button (row, "Begin", ME_NewCharacter, 0, "Begins a new character from the first parts there are, on the skeleton parts/human");
	ME_Rule (right);

	me.view_box = UI_Add (right, UI_VBOX, "");
	UI_SetSpacing (me.view_box, 5);
	row = ME_Row (me.view_box, "Frame", 44);
	ME_Button (row, "<", ME_FrameStep, -1, "The frame before (Left)");
	me.frame_edit = ME_Edit (row, ME_FrameTyped, NULL, "A frame's number, then Enter");
	ME_Button (row, ">", ME_FrameStep, 1, "The next frame (Right)");
	me.frame_name = UI_Add (me.view_box, UI_LABEL, "");
	me.play = UI_Add (me.view_box, UI_CHECKBOX, "Play every frame (Space)");
	UI_SetAction (me.play, ME_PlayToggled, NULL);

	row = ME_Row (me.view_box, "Skin", 44);
	ME_Button (row, "<", ME_SkinStep, -1, "The skin before");
	me.skin_label = UI_Add (row, UI_LABEL, "");
	UI_SetExpand (me.skin_label, true, false);
	ME_Button (row, ">", ME_SkinStep, 1, "The next skin");

	ME_Rule (right);
	me.floor = UI_Add (right, UI_CHECKBOX, "A floor under it");
	UI_SetChecked (me.floor, true);
	me.bounds = UI_Add (right, UI_CHECKBOX, "The box it is taken to fill");
	me.turn = UI_Add (right, UI_CHECKBOX, "Turn it slowly");
	ME_Button (right, "Look at all of it", ME_Recentre, 0, "Puts the whole model in view (F)");

	/* Changing its shape: how to begin, and then the tools. */
	me.edit_start = UI_Add (right, UI_VBOX, "");
	UI_SetSpacing (me.edit_start, 5);
	ME_Rule (me.edit_start);
	ME_Button (me.edit_start, "Change its shape", ME_EditStart, 0, "Points and triangles of an MD5 model can be moved, added and taken away");

	me.edit_box = UI_Add (right, UI_VBOX, "");
	UI_SetSpacing (me.edit_box, 5);
	ME_Rule (me.edit_box);
	UI_Add (me.edit_box, UI_LABEL, "Shape");
	me.edit_info = UI_Add (me.edit_box, UI_LABEL, "");
	me.edit_where = UI_Add (me.edit_box, UI_LABEL, "");
	row = ME_Row (me.edit_box, "Choose", 44);
	me.edit_points = ME_Button (row, "Points", ME_EditMode, 0, "Click chooses points (1)");
	me.edit_faces = ME_Button (row, "Triangles", ME_EditMode, 1, "Click chooses triangles (2)");
	me.edit_joints = ME_Button (row, "Joints", ME_EditMode, 2, "Click chooses a joint, and a drag moves it (3)");
	ME_Button (row, "All", ME_EditDo, 7, "Chooses everything (A)");
	row = ME_Row (me.edit_box, "Surface", 44);
	ME_Button (row, "<", ME_EditSurfaceStep, -1, "The surface before: what is added goes to the one shown");
	me.edit_surface = UI_Add (row, UI_LABEL, "");
	UI_SetExpand (me.edit_surface, true, false);
	ME_Button (row, ">", ME_EditSurfaceStep, 1, "The next surface");
	ME_Button (row, "New", ME_EditSurfaceNew, 0, "A new surface, with a picture of its own");
	row = ME_Row (me.edit_box, "Picture", 44);
	me.edit_shader = ME_Edit (row, ME_EditShaderTyped, NULL, "The surface's picture, by its path without an ending; then Enter");
	row = ME_Row (me.edit_box, "Colour", 44);
	me.mat_colour = ME_Edit (row, ME_MaterialTyped, (void *)(intptr_t)HAS_COLOUR, "What the surface's picture is multiplied by: red, green and blue; then Enter. Empty for none");
	row = ME_Row (me.edit_box, "Rough", 44);
	me.mat_rough = ME_Edit (row, ME_MaterialTyped, (void *)(intptr_t)HAS_ROUGHNESS, "How rough it is, 0 a mirror to 1 chalk; then Enter. Empty for the default");
	UI_Add (row, UI_LABEL, "Metal");
	me.mat_metal = ME_Edit (row, ME_MaterialTyped, (void *)(intptr_t)HAS_METALNESS, "How much it is metal, 0 to 1; then Enter. Empty for none");
	row = ME_Row (me.edit_box, "Glow", 44);
	me.mat_glow = ME_Edit (row, ME_MaterialTyped, (void *)(intptr_t)HAS_GLOW, "The light it gives: how much, then red, green and blue if not white, as 4 1 0.6 0.3; then Enter. Empty for none");
	row = ME_Row (me.edit_box, "Add", 44);
	ME_Button (row, "Box", ME_EditDo, 0, "A box where the eye is looking");
	ME_Button (row, "Prism", ME_EditDo, 1, "A prism of twelve sides where the eye is looking");
	ME_Button (row, "Ball", ME_EditDo, 10, "A ball where the eye is looking");
	ME_Button (row, "Square", ME_EditDo, 11, "A flat square facing up, where the eye is looking");
	row = ME_Row (me.edit_box, "Do", 44);
	ME_Button (row, "Push out", ME_EditDo, 2, "Pushes the chosen triangles out, with walls behind them (E)");
	ME_Button (row, "Delete", ME_EditDo, 3, "Takes away what is chosen (Delete)");
	ME_Button (row, "Flip", ME_EditDo, 4, "Turns the chosen triangles to face the other way");
	row = ME_Row (me.edit_box, "", 44);
	ME_Button (row, "Cut", ME_EditDo, 12, "Cuts every side of the chosen triangles in two: each becomes four (C)");
	ME_Button (row, "Fill", ME_EditDo, 13, "Makes triangles between the chosen points, facing the eye");
	ME_Button (row, "Copy", ME_EditDo, 14, "The chosen triangles again, in the same place (Ctrl+D)");
	ME_Button (row, "Mirror", ME_EditDo, 15, "The chosen triangles again on the other side: left and right, or across the axis a drag is held to");
	row = ME_Row (me.edit_box, "", 44);
	ME_Button (row, "Weld", ME_EditDo, 5, "Chosen points that are in one place become one point");
	ME_Button (row, "Detach", ME_EditDo, 17, "The chosen triangles get points of their own: a hard edge, and they come away when moved");
	ME_Button (row, "Collapse", ME_EditDo, 18, "The chosen points become one, at their middle");
	row = ME_Row (me.edit_box, "", 44);
	ME_Button (row, "Inset", ME_EditDo, 22, "A smaller copy of the chosen triangles inside them, joined to them by a ring (I)");
	ME_Button (row, "Smooth", ME_EditDo, 23, "Draws the chosen points halfway toward their neighbours: again for more (S)");
	row = ME_Row (me.edit_box, "Choose", 44);
	ME_Button (row, "Joined", ME_EditDo, 16, "Everything joined to what is chosen (L)");
	ME_Button (row, "Nothing", ME_EditDo, 21, "Lets go of everything");
	row = ME_Row (me.edit_box, "Snap", 44);
	me.edit_snap = ME_Edit (row, ME_EditSnapTyped, NULL, "Puts the chosen points on a grid of so many units; then Enter");
	row = ME_Row (me.edit_box, "Picture", 44);
	ME_Button (row, "Lay", ME_EditDo, 6, "Lays the picture on the chosen triangles from the side each faces");
	me.edit_slide = ME_Edit (row, ME_EditSlideTyped, NULL, "Slides the picture on the chosen triangles: across and down; then Enter");
	me.edit_size = ME_Edit (row, ME_EditSizeTyped, NULL, "Sizes the picture on the chosen triangles: one number or two; then Enter");
	row = ME_Row (me.edit_box, "Joint", 44);
	ME_Button (row, "<", ME_EditJointStep, -1, "The joint before");
	me.edit_joint = UI_Add (row, UI_LABEL, "");
	UI_SetExpand (me.edit_joint, true, false);
	ME_Button (row, ">", ME_EditJointStep, 1, "The next joint");
	row = ME_Row (me.edit_box, "", 44);
	ME_Button (row, "Add", ME_EditJointAdd, 0, "A new joint hanging from this one: at the middle of what is chosen, or a little above this one");
	ME_Button (row, "Remove", ME_EditJointRemove, 0, "Takes this joint away: what it held, and what hung from it, go to the joint it hung from");
	me.edit_joint_name = ME_Edit (row, ME_EditJointNameTyped, NULL, "This joint's name: letters, digits and underscores; then Enter");
	me.edit_carry = UI_Add (me.edit_box, UI_CHECKBOX, "A joint dragged takes those hanging from it");
	UI_SetChecked (me.edit_carry, true);
	row = ME_Row (me.edit_box, "", 44);
	ME_Button (row, "Hold", ME_EditDo, 19, "What is chosen is held by this joint alone");
	ME_Button (row, "Its own", ME_EditDo, 20, "Chooses what this joint holds more than any other does");
	me.edit_share = ME_Edit (row, ME_EditShareTyped, NULL, "A share, 0 to 1: the joint holds what is chosen for so much, and what held it holds it for the rest; then Enter");
	row = ME_Row (me.edit_box, "Move", 44);
	me.edit_move = ME_Edit (row, ME_EditMoveTyped, NULL, "Moves what is chosen by so much forward, to the left and up; then Enter");
	row = ME_Row (me.edit_box, "Scale", 44);
	me.edit_scale = ME_Edit (row, ME_EditScaleTyped, NULL, "Scales what is chosen about its middle: one number, or three; then Enter");
	row = ME_Row (me.edit_box, "Turn", 44);
	me.edit_turn = ME_Edit (row, ME_EditTurnTyped, NULL, "Turns what is chosen about its middle: an axis and degrees, as z 90; then Enter");
	row = ME_Row (me.edit_box, "", 44);
	ME_Button (row, "Undo", ME_EditDo, 8, "Back to before the last change (Ctrl+Z)");
	ME_Button (row, "Redo", ME_EditDo, 9, "Forward again (Ctrl+Y)");
	row = ME_Row (me.edit_box, "", 44);
	ME_Button (row, "Save", ME_EditSave, 0, "Writes the model (Ctrl+S)");
	ME_Button (row, "Export .obj", ME_EditExport, 0, "Writes the shape as an .obj beside the model, for another program");
	ME_Button (row, "Done", ME_EditDone, 0, "Back to looking at models");
	ME_Button (me.edit_box, "Leave without saving", ME_EditDone, 1, "Back to looking at models, and the changes are lost");
	UI_SetVisible (me.edit_box, false);

	/* A character's parts. */
	me.chr_box = UI_Add (right, UI_VBOX, "");
	UI_SetSpacing (me.chr_box, 5);
	ME_Rule (me.chr_box);
	UI_Add (me.chr_box, UI_LABEL, "Character");
	me.chr_file = UI_Add (me.chr_box, UI_LABEL, "");
	row = ME_Row (me.chr_box, "Name", 44);
	me.chr_name = ME_Edit (row, ME_NameTyped, NULL, "Who they are, as people are to read it; then Enter");
	row = ME_Row (me.chr_box, "Skin", 44);
	me.chr_skin = ME_Edit (row, ME_SkinTyped, NULL, "The colour of what is skin: red, green and blue, then Enter");
	for (int i = 0; i < SLOTS_MOST; ++i)
	{
		slot_row_t *slot = &me.slots[i];
		slot->row = ME_Row (me.chr_box, NULL, 0);
		slot->label = UI_Add (slot->row, UI_LABEL, "");
		UI_SetMinSize (slot->label, 44, 0);
		ME_Button (slot->row, "<", ME_SlotStep, i, "The part before, or none");
		slot->name = UI_Add (slot->row, UI_LABEL, "");
		UI_SetExpand (slot->name, true, false);
		ME_Button (slot->row, ">", ME_SlotStep, i + SLOTS_MOST, "The next part, or none");
		slot->tint_row = ME_Row (me.chr_box, "  tint", 44);
		slot->tint = ME_Edit (slot->tint_row, ME_TintTyped, slot, "The part's colour: red, green and blue, then Enter");
		UI_SetVisible (slot->row, false);
		UI_SetVisible (slot->tint_row, false);
	}
	row = ME_Row (me.chr_box, "Face", 44);
	ME_Button (row, "<", ME_FaceStep, -1, "The expression before");
	me.chr_face = UI_Add (row, UI_LABEL, "");
	UI_SetExpand (me.chr_face, true, false);
	ME_Button (row, ">", ME_FaceStep, 1, "The next expression");
	row = ME_Row (me.chr_box, "", 44);
	me.chr_add_face = ME_Edit (row, ME_FaceAdd, NULL, "A new expression's name; then Enter. A part shows it where it has a picture for it");
	ME_Button (row, "Add", ME_FaceAdd, 0, "Adds the expression named");
	ME_Button (row, "Remove", ME_FaceRemove, 0, "Takes away the expression shown: not neutral");
	row = ME_Row (me.chr_box, "Pose", 44);
	ME_Button (row, "<", ME_PoseStep, -1, "The pose or animation before");
	me.chr_pose = UI_Add (row, UI_LABEL, "");
	UI_SetExpand (me.chr_pose, true, false);
	ME_Button (row, ">", ME_PoseStep, 1, "The next pose or animation");
	row = ME_Row (me.chr_box, "", 44);
	me.chr_add_pose = ME_Edit (row, ME_PoseAdd, NULL, "A pose, name and frame, as lean 3; or an animation, name, first, last, rate and loop if it loops, as pace 20 31 8 loop; then Enter");
	ME_Button (row, "Add", ME_PoseAdd, 0, "Adds the pose or animation written");
	ME_Button (row, "Remove", ME_PoseRemove, 0, "Takes away the pose or animation shown: only the character's own, not the skeleton's");
	ME_Button (me.chr_box, "Save and build", ME_Save, 0, "Writes the .chr and builds the model the game loads");
	UI_SetVisible (me.chr_box, false);

	/* Along the bottom, what has just happened. */
	ui_control_t *bar = UI_Add (root, UI_PANEL, "");
	UI_SetRect (bar, (ui_edges_t){0, 1, 1, 1}, (ui_edges_t){0, -STATUS_HIGH, 0, 0});
	me.status = UI_Add (bar, UI_LABEL, "");
	UI_SetRect (me.status, (ui_edges_t){0, 0, 1, 1}, (ui_edges_t){8, 4, -8, -2});
	UI_SetRect (me.list_panel, (ui_edges_t){0, 0, 0, 1}, (ui_edges_t){0, 0, LIST_WIDE, -STATUS_HIGH});
	UI_SetRect (me.panel, (ui_edges_t){1, 0, 1, 1}, (ui_edges_t){-PANEL_WIDE, 0, 0, -STATUS_HIGH});
}

static void ME_Destroy (void)
{
	if (me.ui) UI_Destroy (me.ui);
	me.ui = NULL;
	me.list_panel = me.filter = me.list = me.panel = me.status = me.title = me.info = me.frame_edit = me.frame_name = me.play = me.skin_label = NULL;
	me.floor = me.bounds = me.turn = me.chr_box = me.chr_name = me.chr_skin = me.chr_face = me.chr_pose = me.chr_file = NULL;
	me.edit_start = me.new_name = me.edit_box = me.edit_info = me.edit_points = me.edit_faces = me.edit_surface = me.edit_shader = me.edit_move = me.edit_scale = me.edit_turn = NULL;
	me.edit_joint = me.edit_snap = me.edit_slide = me.edit_size = me.edit_share = me.view_box = me.edit_where = me.new_box = NULL;
	me.edit_joints = me.edit_joint_name = me.edit_carry = me.new_character = me.chr_add_face = me.chr_add_pose = NULL;
	me.mat_colour = me.mat_rough = me.mat_metal = me.mat_glow = NULL;
	memset (me.slots, 0, sizeof (me.slots));
}

static void ME_Enter (const char *path)
{
	if (cls.state == ca_dedicated) return;
	if (EditorUI_IsActive ())
	{
		Con_Printf ("The map editor is open: the model editor is a screen of its own\n");
		return;
	}
	if (!me.active)
	{
		Key_ClearStates ();
		me.scale = EditorUI_Scale ();
		ME_Create ();
		me.active = true;
		me.then = realtime;
		ME_Rescan ();
	}
	key_dest = key_game;
	IN_Deactivate (true);
	if (path && path[0])
		ME_Open (path);
	else if (!me.path[0] && me.name_count)
		ME_Open (me.names[0]);
	else
		ME_Open (me.path);
}

static void ME_Leave (void)
{
	if (!me.active) return;
	ME_ForgetPreviews (0, me.written_count);
	me.shape_unsaved = false;
	ME_StopEditing ();
	ME_ForgetPictures ();
	ME_Destroy ();
	me.active = false;
	me.model = NULL;
	me.header = NULL;
	me.drag = 0;
	Key_ClearStates ();
	if (cls.state == ca_connected)
		IN_Activate ();
	else
		key_dest = key_console;
}

qboolean ModelEditor_IsActive (void)
{
	return me.active;
}

qboolean ModelEditor_WantsText (void)
{
	return me.active && me.ui && UI_WantsText (me.ui);
}

void ModelEditor_TextInput (const char *utf8)
{
	if (me.active && me.ui) UI_TextInput (me.ui, utf8);
}

void ModelEditor_Frame (void)
{
	if (!me.active || !me.ui) return;
	const double now = realtime, passed = CLAMP (0.0, now - me.then, 0.25);
	me.then = now;
	/* A model whose textures are not all in memory is not shown at its sharpest: the line says how much is held. */
	static double told;
	if (me.info && fabs (now - told) >= 0.25)
	{
		char textures[96], line[sizeof (me.info_text) + sizeof (textures) + 4];
		told = now;
		if (TexMgr_StreamStatus (textures, sizeof (textures)))
		{
			q_snprintf (line, sizeof (line), "%s%s%s", me.info_text, me.info_text[0] ? "  |  " : "", textures);
			UI_SetText (me.info, line);
		}
	}
	const float scale = EditorUI_Scale ();
	if (scale != me.scale)
	{
		me.scale = scale;
		me.theme.line_height = ceilf (Draw_UILineHeight (TEXT_EM * me.scale) / me.scale);
		UI_SetTheme (me.ui, &me.theme);
	}
	me.view[0] = ME_Pixel (LIST_WIDE);
	me.view[1] = 0;
	me.view[2] = q_max ((float)glwidth - ME_Pixel (LIST_WIDE) - ME_Pixel (PANEL_WIDE), 16.0f);
	me.view[3] = q_max ((float)glheight - ME_Pixel (STATUS_HIGH), 16.0f);

	int x, y;
	IN_GetMousePos (&x, &y);
	if (key_dest == key_game)
	{
		if (me.drag == 1)
		{
			me.yaw -= (float)(x - me.mouse_x) * 0.008f;
			me.pitch = CLAMP (-1.5f, me.pitch + (float)(y - me.mouse_y) * 0.008f, 1.5f);
		}
		else if (me.drag == 2)
		{
			vec3_t forward, right, up;
			ME_Basis (forward, right, up);
			const float each = me.distance / ME_Focal ();
			VectorMA (me.target, -(float)(x - me.mouse_x) * each, right, me.target);
			VectorMA (me.target, (float)(y - me.mouse_y) * each, up, me.target);
		}
	}
	else
		me.drag = 0;
	if (me.editing && me.moving && key_dest == key_game && (x != me.mouse_x || y != me.mouse_y))
	{
		/* What is chosen goes with the pointer, across the view at its own distance from the eye; or along one axis.
		 * In joints, the joint goes, and those hanging from it with it if they are to be carried. */
		vec3_t eye, forward, right, up;
		float  middle[3];
		ME_Eye (eye, forward, right, up);
		const qboolean joint = me.by_joint && me.joint >= 0 && me.joint < me.shape.joint_count;
		if (joint) VectorCopy (me.shape.joints[me.joint].at, middle);
		if (joint || Mesh_ChosenMiddle (&me.shape, middle))
		{
			vec3_t from;
			float  by[3];
			VectorSubtract (middle, eye, from);
			const float each = q_max (DotProduct (from, forward), 1.0f) / ME_Focal ();
			for (int i = 0; i < 3; ++i)
				by[i] = (right[i] * (float)(x - me.mouse_x) - up[i] * (float)(y - me.mouse_y)) * each;
			if (me.axis >= 0)
				for (int i = 0; i < 3; ++i)
					if (i != me.axis) by[i] = 0;
			if (!me.moved) ME_Remember ();
			me.moved = true;
			if (joint)
				Mesh_MoveJoint (&me.shape, me.joint, by, !me.edit_carry || UI_IsChecked (me.edit_carry));
			else
				Mesh_Move (&me.shape, by);
		}
	}
	/* What a click would choose is shown before it is clicked. */
	me.hover_kind = 0;
	if (me.editing && !me.moving && !me.marquee && !me.drag && key_dest == key_game && !UI_GetModal (me.ui))
		me.hover_kind = ME_UnderPointer (&me.hover_surface, &me.hover_index);
	if (key_dest != key_game) me.moving = me.marquee = false;
	me.mouse_x = x;
	me.mouse_y = y;
	if (me.turn && UI_IsChecked (me.turn) && !me.drag && !me.editing) me.yaw += (float)passed * 0.6f;
	if (me.editing)
	{
		for (int i = 0; i < me.shape.surface_count && i < (int)countof (me.surface_pictures); ++i)
		{
			me.surface_pictures[i] = ME_Picture (me.shape.surfaces[i].shader);
			const picture_t *picture = ME_PictureOf (me.shape.surfaces[i].shader);
			for (int k = 0; k < 3; ++k)
				me.surface_colours[i][k] = picture ? CLAMP (0.0f, picture->colour[k], 1.0f) : 1.0f;
		}
		ME_ShowShape ();
	}

	ME_Prepare ();
	if (me.playing && me.model)
	{
		const int count = me.play_last - me.play_first + 1;
		int		  along = (int)((now - me.play_began) * me.play_rate);
		if (me.play_loop)
			along %= q_max (count, 1);
		else if (along >= count)
		{
			along = count - 1;
			ME_StopPlaying ();
		}
		me.frame = CLAMP (0, me.play_first + along, me.frames - 1);
	}
	ME_ShowFrame ();
	if (!me.editing) ME_ShowInfo ();

	UI_Layout (me.ui, (float)glwidth / me.scale, (float)glheight / me.scale);
	UI_SetTime (me.ui, realtime);
	if (key_dest == key_game) UI_MouseMove (me.ui, (float)x / me.scale, (float)y / me.scale);
}

static qboolean ME_Point (const vec3_t point, const vec3_t eye, const vec3_t forward, const vec3_t right, const vec3_t up, float screen[3]);

/* What is under the pointer, as clicks choose now: a triangle, the point nearest it, or the joint nearest it.
 * Returns its kind (1 a point, 2 a triangle, 3 a joint) and where it is, or 0. */
static int ME_UnderPointer (int *surface, int *index)
{
	vec3_t eye, forward, right, up;
	ME_Eye (eye, forward, right, up);
	*surface = *index = -1;
	if (!ME_InView (me.mouse_x, me.mouse_y)) return 0;
	if (me.by_joint)
	{
		float nearest = 12.0f * me.scale;
		nearest *= nearest;
		for (int i = 0; i < me.shape.joint_count; ++i)
		{
			float screen[3];
			if (!ME_Point (me.shape.joints[i].at, eye, forward, right, up, screen)) continue;
			const float dx = screen[0] - (float)me.mouse_x, dy = screen[1] - (float)me.mouse_y;
			if (dx * dx + dy * dy < nearest) nearest = dx * dx + dy * dy, *index = i;
		}
		return *index >= 0 ? 3 : 0;
	}
	if (me.by_face)
	{
		const float across = (float)me.mouse_x - (me.view[0] + me.view[2] * 0.5f), below = (float)me.mouse_y - (me.view[1] + me.view[3] * 0.5f), focal = ME_Focal ();
		float		direction[3];
		for (int i = 0; i < 3; ++i)
			direction[i] = forward[i] * focal + right[i] * across - up[i] * below;
		return Mesh_PickTriangle (&me.shape, eye, direction, surface, index, NULL) ? 2 : 0;
	}
	float nearest = 10.0f * me.scale;
	nearest *= nearest;
	for (int i = 0; i < me.shape.surface_count; ++i)
		for (int k = 0; k < me.shape.surfaces[i].point_count; ++k)
		{
			float screen[3];
			if (!ME_Point (me.shape.surfaces[i].points[k].at, eye, forward, right, up, screen)) continue;
			const float dx = screen[0] - (float)me.mouse_x, dy = screen[1] - (float)me.mouse_y, apart = dx * dx + dy * dy;
			if (apart < nearest) nearest = apart, *surface = i, *index = k;
		}
	return *index >= 0 ? 1 : 0;
}

/* The left button on the shape: what is under the pointer is chosen, and can then be dragged. False if nothing is
 * there, and the press is the eye's. */
static qboolean ME_ChooseAtPointer (void)
{
	int		   surface, index;
	const int  kind = ME_UnderPointer (&surface, &index);
	bool	  *chosen = kind == 1 ? &me.shape.surfaces[surface].points[index].chosen : kind == 2 ? &me.shape.surfaces[surface].triangles[index].chosen : NULL;
	if (kind == 3)
	{
		/* A joint: it is the one points are given to, and a drag moves it. */
		me.joint = index;
		me.moving = true;
		me.moved = false;
		ME_ShowShape ();
		return true;
	}
	if (me.by_joint) return false;
	if (!chosen)
	{
		if (!me.shift) Mesh_ChooseNone (&me.shape);
		return false;
	}
	if (me.shift)
		*chosen = !*chosen;
	else if (!*chosen)
	{
		Mesh_ChooseNone (&me.shape);
		*chosen = true;
	}
	me.moving = *chosen;
	me.moved = false;
	return true;
}

/* What is inside the box drawn with the pointer is chosen: points, or triangles by their middles. With Shift, as well
 * as what was chosen. */
static void ME_ChooseInBox (void)
{
	vec3_t eye, forward, right, up;
	ME_Eye (eye, forward, right, up);
	const float left = (float)q_min (me.marquee_x, me.mouse_x), top = (float)q_min (me.marquee_y, me.mouse_y);
	const float right_edge = (float)q_max (me.marquee_x, me.mouse_x), bottom = (float)q_max (me.marquee_y, me.mouse_y);
	if (!me.shift) Mesh_ChooseNone (&me.shape);
	for (int i = 0; i < me.shape.surface_count; ++i)
	{
		mesh_surface_t *s = &me.shape.surfaces[i];
		float			screen[3];
		for (int k = 0; !me.by_face && k < s->point_count; ++k)
			if (ME_Point (s->points[k].at, eye, forward, right, up, screen) && screen[0] >= left && screen[0] <= right_edge && screen[1] >= top && screen[1] <= bottom)
				s->points[k].chosen = true;
		for (int k = 0; me.by_face && k < s->triangle_count; ++k)
		{
			const float *a = s->points[s->triangles[k].points[0]].at, *b = s->points[s->triangles[k].points[1]].at, *c = s->points[s->triangles[k].points[2]].at;
			const vec3_t middle = {(a[0] + b[0] + c[0]) / 3, (a[1] + b[1] + c[1]) / 3, (a[2] + b[2] + c[2]) / 3};
			if (ME_Point (middle, eye, forward, right, up, screen) && screen[0] >= left && screen[0] <= right_edge && screen[1] >= top && screen[1] <= bottom)
				s->triangles[k].chosen = true;
		}
	}
	ME_ShowShape ();
}

qboolean ModelEditor_KeyEvent (int key, qboolean down)
{
	if (!me.active || !me.ui) return false;
	const float x = (float)me.mouse_x / me.scale, y = (float)me.mouse_y / me.scale;
	if (key == K_SHIFT)
	{
		me.shift = down;
		return true;
	}
	if (key == K_CTRL)
	{
		me.ctrl = down;
		return true;
	}
	if (key >= K_MOUSE1 && key <= K_MOUSE3)
	{
		const int button = key == K_MOUSE1 ? 1 : key == K_MOUSE2 ? 2 : 3;
		if (!down && me.marquee)
		{
			me.marquee = false;
			ME_ChooseInBox ();
			UI_MouseButton (me.ui, button, false, x, y);
			return true;
		}
		if (!down && (me.drag || me.moving))
		{
			me.drag = 0;
			me.moving = false;
			UI_MouseButton (me.ui, button, false, x, y);
			return true;
		}
		if (UI_MouseButton (me.ui, button, down, x, y)) return true;
		if (down && ME_InView (me.mouse_x, me.mouse_y))
		{
			UI_Focus (me.ui, NULL);
			/* Looking at a model, the left button takes the eye round it and the others across it. Changing a shape,
			 * the left button is for the shape where there is some of it under the pointer, and the right takes the
			 * eye round. */
			if (me.editing && button == 1 && me.ctrl)
			{
				me.marquee = true;
				me.marquee_x = me.mouse_x, me.marquee_y = me.mouse_y;
				return true;
			}
			if (me.editing && button == 1 && ME_ChooseAtPointer ()) return true;
			me.drag = me.editing ? (button == 3 ? 2 : 1) : (button == 1 ? 1 : 2);
		}
		return true;
	}
	if (key == K_MWHEELUP || key == K_MWHEELDOWN)
	{
		if (!down) return true;
		if (UI_Scroll (me.ui, x, y, 0, key == K_MWHEELUP ? -40.0f : 40.0f)) return true;
		if (ME_InView (me.mouse_x, me.mouse_y)) me.distance = CLAMP (2.0f, me.distance * (key == K_MWHEELUP ? 0.88f : 1.0f / 0.88f), 16384.0f);
		return true;
	}
	const qboolean typing = UI_WantsText (me.ui);
	if (key == K_ESCAPE)
	{
		if (!down) return true;
		if (typing || UI_GetFocus (me.ui))
			UI_Focus (me.ui, NULL);
		else if (me.editing)
			ME_EditDone (NULL, NULL); /* back to looking, unless there is something to save */
		else
			ME_Leave ();
		return true;
	}
	/* The console and a screenshot are the engine's, whatever keys they are on; and so are the function keys, with
	 * whatever is bound to them. */
	if (key >= K_F1 && key <= K_F12) return false;
	if (!typing && keybindings[key] && (!strcmp (keybindings[key], "toggleconsole") || !strncmp (keybindings[key], "screenshot", 10))) return false;
	ui_key_t mapped = 0;
	switch (key)
	{
	case K_TAB:
		mapped = UI_KEY_TAB;
		break;
	case K_ENTER:
	case K_KP_ENTER:
		mapped = UI_KEY_ENTER;
		break;
	case K_LEFTARROW:
		mapped = UI_KEY_LEFT;
		break;
	case K_RIGHTARROW:
		mapped = UI_KEY_RIGHT;
		break;
	case K_UPARROW:
		mapped = UI_KEY_UP;
		break;
	case K_DOWNARROW:
		mapped = UI_KEY_DOWN;
		break;
	case K_HOME:
		mapped = UI_KEY_HOME;
		break;
	case K_END:
		mapped = UI_KEY_END;
		break;
	case K_BACKSPACE:
		mapped = UI_KEY_BACKSPACE;
		break;
	case K_DEL:
		mapped = UI_KEY_DELETE;
		break;
	case K_PGUP:
		mapped = UI_KEY_PAGE_UP;
		break;
	case K_PGDN:
		mapped = UI_KEY_PAGE_DOWN;
		break;
	default:
		break;
	}
	if (typing || UI_GetFocus (me.ui))
	{
		if (mapped) UI_Key (me.ui, mapped, down, me.shift);
		return true;
	}
	if (!down) return true;
	if (me.editing)
	{
		if (me.ctrl)
		{
			if (key == 'z') ME_EditDo (NULL, (void *)(intptr_t)8);
			if (key == 'y') ME_EditDo (NULL, (void *)(intptr_t)9);
			if (key == 'd') ME_EditDo (NULL, (void *)(intptr_t)14);
			if (key == 's') ME_SaveShape ();
			return true;
		}
		if (key == 'c') ME_EditDo (NULL, (void *)(intptr_t)12);
		if (key == 'i') ME_EditDo (NULL, (void *)(intptr_t)22);
		if (key == 's') ME_EditDo (NULL, (void *)(intptr_t)23);
		if (key == 'l') ME_EditDo (NULL, (void *)(intptr_t)16);
		switch (key)
		{
		case 'e':
			ME_EditDo (NULL, (void *)(intptr_t)2);
			break;
		case K_DEL:
			ME_EditDo (NULL, (void *)(intptr_t)3);
			break;
		case 'a':
			ME_EditDo (NULL, (void *)(intptr_t)7);
			break;
		case '1':
			ME_EditMode (NULL, NULL);
			break;
		case '2':
			ME_EditMode (NULL, (void *)(intptr_t)1);
			break;
		case '3':
			ME_EditMode (NULL, (void *)(intptr_t)2);
			break;
		case 'x':
		case 'y':
		case 'z':
			/* A drag is held to this axis; the same key again lets it go. */
			me.axis = me.axis == key - 'x' ? -1 : key - 'x';
			ME_Say (me.axis < 0 ? "A drag moves what is chosen across the view" : "A drag moves what is chosen along %c only: %c again to let go", 'X' + me.axis, 'X' + me.axis);
			break;
		case 'f':
			ME_LookAtModel ();
			break;
		default:
			break;
		}
		return true;
	}
	switch (key)
	{
	case K_LEFTARROW:
		ME_FrameStep (NULL, (void *)(intptr_t)-1);
		break;
	case K_RIGHTARROW:
		ME_FrameStep (NULL, (void *)(intptr_t)1);
		break;
	case K_SPACE:
		if (me.playing)
			ME_StopPlaying ();
		else
			ME_Play (0, me.frames - 1, 10, true);
		break;
	case 'f':
		ME_LookAtModel ();
		break;
	default:
		break;
	}
	return true;
}

/* ---- the picture ---- */

static qboolean ME_Point (const vec3_t point, const vec3_t eye, const vec3_t forward, const vec3_t right, const vec3_t up, float screen[3])
{
	vec3_t from;
	VectorSubtract (point, eye, from);
	const float away = DotProduct (from, forward);
	if (away < 1.0f) return false;
	const float focal = ME_Focal ();
	screen[0] = me.view[0] + me.view[2] * 0.5f + focal * DotProduct (from, right) / away;
	screen[1] = me.view[1] + me.view[3] * 0.5f - focal * DotProduct (from, up) / away;
	screen[2] = 1.0f / away;
	return true;
}

static void ME_Line (cb_context_t *cbx, const vec3_t a, const vec3_t b, const vec3_t eye, const vec3_t forward, const vec3_t right, const vec3_t up, const float colour[4])
{
	float from[3], to[3];
	if (!ME_Point (a, eye, forward, right, up, from) || !ME_Point (b, eye, forward, right, up, to)) return;
	const float dx = to[0] - from[0], dy = to[1] - from[1], length = sqrtf (dx * dx + dy * dy);
	if (length < 0.01f || length > 16384.0f) return;
	const float nx = -dy / length * 0.6f * me.scale, ny = dx / length * 0.6f * me.scale;
	/* A very little nearer than it is, so that a line along a surface is not half hidden in it. */
	const float za = q_min (1.0f, from[2] * 1.0008f), zb = q_min (1.0f, to[2] * 1.0008f);
	const float quad[4][3] = {{from[0] + nx, from[1] + ny, za}, {to[0] + nx, to[1] + ny, zb}, {to[0] - nx, to[1] - ny, zb}, {from[0] - nx, from[1] - ny, za}};
	Draw_EditorPolygonColor (cbx, quad, 4, colour, false);
}

/* The shape being changed: its triangles with their pictures, lit plainly, what is chosen in another colour; then
 * the sides of the triangles, and the points where points are what is chosen. */
static void ME_DrawShape (cb_context_t *cbx, const editor_model_view_t *view, const vec3_t eye, const vec3_t forward, const vec3_t right, const vec3_t up)
{
	const int	rect[4] = {view->left, view->top, view->right, view->bottom};
	const float light[3] = {0.39f, -0.52f, 0.76f};
	Draw_EditorWorldBegin (cbx, view->projection, rect);
	for (int i = 0; i < me.shape.surface_count; ++i)
	{
		const mesh_surface_t *s = &me.shape.surfaces[i];
		gltexture_t			 *picture = i < (int)countof (me.surface_pictures) && me.surface_pictures[i] ? me.surface_pictures[i] : whitetexture;
		/* For how large the surface's picture is drawn (TexMgr_Want): its area, the area of the picture it is mapped to, and a box around it. */
		double area = 0, picture_area = 0;
		float  low[3] = {FLT_MAX, FLT_MAX, FLT_MAX}, high[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
		for (int k = 0; k < s->triangle_count; ++k)
		{
			const mesh_triangle_t *t = &s->triangles[k];
			float				   xyz[3][3], st[3][2];
			for (int c = 0; c < 3; ++c)
			{
				memcpy (xyz[c], s->points[t->points[c]].at, sizeof (xyz[c]));
				memcpy (st[c], t->uv[c], sizeof (st[c]));
				for (int a = 0; a < 3; ++a)
				{
					low[a] = q_min (low[a], xyz[c][a]);
					high[a] = q_max (high[a], xyz[c][a]);
				}
			}
			const float u[3] = {xyz[2][0] - xyz[0][0], xyz[2][1] - xyz[0][1], xyz[2][2] - xyz[0][2]}, v[3] = {xyz[1][0] - xyz[0][0], xyz[1][1] - xyz[0][1], xyz[1][2] - xyz[0][2]};
			const float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
			const float length = sqrtf (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
			area += 0.5 * length;
			picture_area += 0.5 * fabs ((double)(st[1][0] - st[0][0]) * (st[2][1] - st[0][1]) - (double)(st[2][0] - st[0][0]) * (st[1][1] - st[0][1]));
			/* Half lit where it faces away from the light, and not quite white where it faces it: a shape of one colour still shows its sides. */
			const float lit = 0.34f + 0.5f * (length > 0 ? q_max ((n[0] * light[0] + n[1] * light[1] + n[2] * light[2]) / length, 0.0f) : 0.0f);
			float		rgb[3] = {lit, lit, lit};
			if (t->chosen) rgb[0] = q_min (1.0f, lit * 1.3f), rgb[1] = lit * 0.72f, rgb[2] = lit * 0.3f;
			if (i < (int)countof (me.surface_colours))
				for (int k = 0; k < 3; ++k)
					rgb[k] *= me.surface_colours[i][k];
			Draw_EditorWorldPolygon (cbx, picture, xyz, st, 3, rgb);
		}
		if (picture->shared || picture->openpbr)
		{
			float texels = TEXMGR_WANT_FULL;
			if (area > 0 && picture_area > 0)
			{
				const float center[3] = {0.5f * (low[0] + high[0]), 0.5f * (low[1] + high[1]), 0.5f * (low[2] + high[2])};
				const float radius = 0.5f * sqrtf ((high[0] - low[0]) * (high[0] - low[0]) + (high[1] - low[1]) * (high[1] - low[1]) + (high[2] - low[2]) * (high[2] - low[2]));
				/* Twice the size at which a texel is a pixel on average, as a model's skin is asked for when it is drawn. */
				texels = 2.0f * TexMgr_PixelsPerUnit (view->projection, center, radius, (float)(view->bottom - view->top)) / (float)sqrt (picture_area / area);
			}
			TexMgr_Want (picture, texels);
		}
	}
	Draw_EditorWorldEnd (cbx);
	const VkRect2D within = {{view->left, view->top}, {(uint32_t)(view->right - view->left), (uint32_t)(view->bottom - view->top)}};
	vkCmdSetScissor (cbx->cb, 0, 1, &within);
	const float side[4] = {0.05f, 0.06f, 0.08f, 1}, side_chosen[4] = {1.0f, 0.85f, 0.25f, 1}, dot[4] = {0.75f, 0.80f, 0.90f, 1};
	if (Mesh_TriangleCount (&me.shape) > 8000) return; /* too many lines to be of use, or to draw one by one */
	for (int i = 0; i < me.shape.surface_count; ++i)
	{
		const mesh_surface_t *s = &me.shape.surfaces[i];
		for (int k = 0; k < s->triangle_count; ++k)
			for (int c = 0; c < 3; ++c)
				ME_Line (cbx, s->points[s->triangles[k].points[c]].at, s->points[s->triangles[k].points[(c + 1) % 3]].at, eye, forward, right, up, s->triangles[k].chosen ? side_chosen : side);
		for (int k = 0; !me.by_face && !me.by_joint && k < s->point_count; ++k)
		{
			float at[3];
			if (!ME_Point (s->points[k].at, eye, forward, right, up, at)) continue;
			const float half = (s->points[k].chosen ? 3.5f : 2.5f) * me.scale, z = q_min (1.0f, at[2] * 1.0016f);
			const float square[4][3] = {{at[0] - half, at[1] - half, z}, {at[0] + half, at[1] - half, z}, {at[0] + half, at[1] + half, z}, {at[0] - half, at[1] + half, z}};
			Draw_EditorPolygonColor (cbx, square, 4, s->points[k].chosen ? side_chosen : dot, false);
		}
	}
}

/* What a click would choose: the sides of the triangle, or a ring round the point, in light blue. */
static void ME_DrawHover (cb_context_t *cbx, const vec3_t eye, const vec3_t forward, const vec3_t right, const vec3_t up)
{
	const float lit[4] = {0.55f, 0.85f, 1.0f, 1};
	if (me.hover_surface < 0 || me.hover_surface >= me.shape.surface_count) return;
	const mesh_surface_t *s = &me.shape.surfaces[me.hover_surface];
	if (me.hover_kind == 2 && me.hover_index < s->triangle_count)
	{
		const mesh_triangle_t *t = &s->triangles[me.hover_index];
		for (int c = 0; c < 3; ++c)
			for (int twice = 0; twice < 2; ++twice) /* drawn twice, a little apart: thicker than a side that is only a side */
			{
				vec3_t a, b;
				VectorCopy (s->points[t->points[c]].at, a);
				VectorCopy (s->points[t->points[(c + 1) % 3]].at, b);
				if (twice)
				{
					vec3_t toward;
					VectorSubtract (eye, a, toward);
					VectorNormalize (toward);
					VectorMA (a, 0.02f, toward, a);
					VectorMA (b, 0.02f, toward, b);
				}
				ME_Line (cbx, a, b, eye, forward, right, up, lit);
			}
	}
	else if (me.hover_kind == 1 && me.hover_index < s->point_count)
	{
		float at[3];
		if (!ME_Point (s->points[me.hover_index].at, eye, forward, right, up, at)) return;
		const float outer = 5.5f * me.scale, inner = 3.5f * me.scale, z = q_min (1.0f, at[2] * 1.002f);
		for (int side = 0; side < 4; ++side)
		{
			/* Four bars round it. */
			const float x0 = side == 1 ? at[0] + inner : at[0] - outer, x1 = side == 0 ? at[0] - inner : at[0] + outer;
			const float y0 = side == 3 ? at[1] + inner : at[1] - outer, y1 = side == 2 ? at[1] - inner : at[1] + outer;
			const float bar[4][3] = {{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}};
			Draw_EditorPolygonColor (cbx, bar, 4, lit, false);
		}
	}
}

void ModelEditor_Draw (cb_context_t *cbx)
{
	if (!me.active || !me.ui) return;
	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
	Draw_FillRGBA (cbx, 0, 0, (float)glwidth, (float)glheight, 0.03f, 0.03f, 0.04f, 1);
	Draw_FillRGBA (cbx, me.view[0], me.view[1], me.view[2], me.view[3], 0.11f, 0.12f, 0.14f, 1);
	Draw_EditorClearDepth (cbx);

	vec3_t eye, forward, right, up;
	ME_Eye (eye, forward, right, up);
	const int left = (int)me.view[0], top = (int)me.view[1], right_edge = (int)(me.view[0] + me.view[2]), bottom = (int)(me.view[1] + me.view[3]);
	const VkRect2D within = {{left, top}, {(uint32_t)(right_edge - left), (uint32_t)(bottom - top)}}, whole = {{0, 0}, {(uint32_t)glwidth, (uint32_t)glheight}};
	editor_model_view_t view;
	if (me.editing)
	{
		if (cbx->subpass_type == SUBPASS_UI && EditorModelPreview_Perspective (&view, glwidth, glheight, left, top, right_edge, bottom, eye, forward, right, up, ME_Focal ()))
		{
			ME_DrawShape (cbx, &view, eye, forward, right, up);
			ME_DrawHover (cbx, eye, forward, right, up);
		}
	}
	else if (me.model && me.header && cbx->subpass_type == SUBPASS_UI &&
			 EditorModelPreview_Perspective (&view, glwidth, glheight, left, top, right_edge, bottom, eye, forward, right, up, ME_Focal ()))
	{
		const float angles[3] = {0, 0, 0};
		vkCmdSetScissor (cbx->cb, 0, 1, &within);
		R_DrawModelEditorAlias (cbx, me.model, me.header, me.frame, me.skin, angles, view.projection);
		/* The model's pipeline has other constants than the interface's: bind that again, and its picture of the window. */
		R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
		cbx->current_canvas = CANVAS_NONE;
		GL_SetCanvas (cbx, CANVAS_DEFAULT);
	}
	vkCmdSetScissor (cbx->cb, 0, 1, &within);
	float mins[3] = {0, 0, 0}, maxs[3] = {0, 0, 0};
	qboolean boxed = false;
	if (me.editing)
		boxed = Mesh_Bounds (&me.shape, mins, maxs);
	else if (me.model)
	{
		boxed = true;
		for (int i = 0; i < 3; ++i)
			mins[i] = me.model->mins[i], maxs[i] = me.model->maxs[i];
	}
	if (boxed)
	{
		if (me.floor && UI_IsChecked (me.floor))
		{
			/* A floor of lines under its feet, a foot of the game's measure apart. */
			const float line[4] = {0.32f, 0.35f, 0.40f, 1}, axis[4] = {0.55f, 0.58f, 0.64f, 1};
			const float level = mins[2], reach = 16.0f * ceilf (q_max (q_max (maxs[0] - mins[0], maxs[1] - mins[1]), 32.0f) / 16.0f);
			for (float at = -reach; at <= reach + 0.5f; at += 16.0f)
			{
				const vec3_t a = {at, -reach, level}, b = {at, reach, level}, c = {-reach, at, level}, d = {reach, at, level};
				ME_Line (cbx, a, b, eye, forward, right, up, at == 0 ? axis : line);
				ME_Line (cbx, c, d, eye, forward, right, up, at == 0 ? axis : line);
			}
		}
		if (me.bounds && UI_IsChecked (me.bounds))
		{
			const float edge[4] = {0.95f, 0.80f, 0.30f, 1};
			for (int i = 0; i < 8; ++i)
				for (int axis = 0; axis < 3; ++axis)
				{
					if (i & (1 << axis)) continue;
					const int	 j = i | (1 << axis);
					const vec3_t a = {i & 1 ? maxs[0] : mins[0], i & 2 ? maxs[1] : mins[1], i & 4 ? maxs[2] : mins[2]};
					const vec3_t b = {j & 1 ? maxs[0] : mins[0], j & 2 ? maxs[1] : mins[1], j & 4 ? maxs[2] : mins[2]};
					ME_Line (cbx, a, b, eye, forward, right, up, edge);
				}
		}
	}
	float chosen_at[3];
	const qboolean joint_axes = me.editing && me.by_joint && me.joint < me.shape.joint_count;
	if (joint_axes) VectorCopy (me.shape.joints[me.joint].at, chosen_at);
	if (joint_axes || (me.editing && Mesh_ChosenMiddle (&me.shape, chosen_at)))
	{
		/* The three axes at the middle of what is chosen, over everything: forward red, left green, up blue. The one a
		 * drag is held to is longer; with none held, all are the same. */
		vec3_t from;
		float  middle[3];
		VectorSubtract (chosen_at, eye, from);
		const float away = DotProduct (from, forward), reach = away > 1 ? away * 36.0f * me.scale / ME_Focal () : 0;
		if (reach > 0 && ME_Point (chosen_at, eye, forward, right, up, middle))
			for (int axis = 0; axis < 3; ++axis)
			{
				const float colour[4] = {axis == 0 ? 1.0f : 0.25f, axis == 1 ? 0.9f : 0.3f, axis == 2 ? 1.0f : 0.3f, 1}, length = reach * (me.axis == axis ? 1.8f : me.axis < 0 ? 1.0f : 0.5f);
				vec3_t		end;
				float		to[3];
				VectorCopy (chosen_at, end);
				end[axis] += length;
				if (!ME_Point (end, eye, forward, right, up, to)) continue;
				const float dx = to[0] - middle[0], dy = to[1] - middle[1], across = sqrtf (dx * dx + dy * dy);
				if (across < 1.0f) continue;
				const float nx = -dy / across * 1.1f * me.scale, ny = dx / across * 1.1f * me.scale;
				const float quad[4][3] = {{middle[0] + nx, middle[1] + ny, 1}, {to[0] + nx, to[1] + ny, 1}, {to[0] - nx, to[1] - ny, 1}, {middle[0] - nx, middle[1] - ny, 1}};
				Draw_EditorPolygonColor (cbx, quad, 4, colour, false);
			}
	}
	if (me.editing && (me.shape.joint_count > 1 || me.by_joint))
	{
		/* The joints, over everything: each to the one it hangs from, and the one points are given to marked. */
		const float bone[4] = {0.30f, 0.85f, 0.95f, 1}, marked[4] = {1.0f, 0.35f, 0.75f, 1};
		for (int i = 0; i < me.shape.joint_count; ++i)
		{
			const mesh_joint_t *joint = &me.shape.joints[i];
			float				at[3], to[3];
			if (!ME_Point (joint->at, eye, forward, right, up, at)) continue;
			if (joint->parent >= 0 && joint->parent < me.shape.joint_count && ME_Point (me.shape.joints[joint->parent].at, eye, forward, right, up, to))
			{
				const float dx = to[0] - at[0], dy = to[1] - at[1], length = sqrtf (dx * dx + dy * dy);
				if (length > 0.5f)
				{
					const float nx = -dy / length * 0.75f * me.scale, ny = dx / length * 0.75f * me.scale;
					const float quad[4][3] = {{at[0] + nx, at[1] + ny, 1}, {to[0] + nx, to[1] + ny, 1}, {to[0] - nx, to[1] - ny, 1}, {at[0] - nx, at[1] - ny, 1}};
					Draw_EditorPolygonColor (cbx, quad, 4, bone, false);
				}
			}
			const qboolean hover = me.hover_kind == 3 && me.hover_index == i;
			const float	   half = (i == me.joint ? 4.5f : hover ? 4.0f : 2.5f) * me.scale, lit[4] = {0.75f, 1.0f, 1.0f, 1};
			const float	   square[4][3] = {{at[0] - half, at[1] - half, 1}, {at[0] + half, at[1] - half, 1}, {at[0] + half, at[1] + half, 1}, {at[0] - half, at[1] + half, 1}};
			Draw_EditorPolygonColor (cbx, square, 4, i == me.joint ? marked : hover ? lit : bone, false);
		}
	}
	vkCmdSetScissor (cbx->cb, 0, 1, &whole);
	if (me.marquee)
	{
		const float x0 = (float)q_min (me.marquee_x, me.mouse_x), y0 = (float)q_min (me.marquee_y, me.mouse_y);
		const float wide = (float)abs (me.mouse_x - me.marquee_x), high = (float)abs (me.mouse_y - me.marquee_y), line = q_max (1.0f, me.scale);
		Draw_FillRGBA (cbx, x0, y0, wide, high, 1.0f, 0.85f, 0.25f, 0.10f);
		Draw_FillRGBA (cbx, x0, y0, wide, line, 1.0f, 0.85f, 0.25f, 0.9f);
		Draw_FillRGBA (cbx, x0, y0 + high - line, wide, line, 1.0f, 0.85f, 0.25f, 0.9f);
		Draw_FillRGBA (cbx, x0, y0, line, high, 1.0f, 0.85f, 0.25f, 0.9f);
		Draw_FillRGBA (cbx, x0 + wide - line, y0, line, high, 1.0f, 0.85f, 0.25f, 0.9f);
	}
	me.cbx = cbx;
	UI_Draw (me.ui);
	me.cbx = NULL;
}

/* ---- the console ---- */

/* model_editor [path]: opens the screen, on a model if one is named */
static void ModelEditor_f (void)
{
	if (Cmd_Argc () > 2)
	{
		Con_Printf ("model_editor [path]: opens the model editor, on a model if one is named, as progs/player.mdl or characters/wren.md5mesh\n");
		return;
	}
	ME_Enter (Cmd_Argc () == 2 ? Cmd_Argv (1) : NULL);
}

/* model_editor_new <name>: opens the screen and begins a new model, so a
 * model can be started without an existing one to copy or change. */
static void ModelEditor_New_f (void)
{
	if (Cmd_Argc () != 2)
	{
		Con_Printf ("model_editor_new <name>: begins a new model, as models/crate; no blanks and no ending\n");
		return;
	}
	if (me.active && me.editing && me.shape_unsaved)
	{
		ME_Say ("The shape has changes that are not saved: Save, or Leave without saving");
		return;
	}
	char name[MAX_QPATH];
	if (!ME_NewModelName (Cmd_Argv (1), name, sizeof (name)))
	{
		Con_Printf ("Give the new model a name with its folder, as models/crate: no blanks and no ending\n");
		return;
	}
	if (!me.active) ME_Enter (NULL);
	if (!me.active) return;
	ME_StartEditing (name);
}
static void ModelEditor_Close_f (void)
{
	ME_Leave ();
}

/* model_edit <what> [...]: what the shape's controls do, by name, for a script or a test */
static void ModelEditor_Edit_f (void)
{
	static const struct
	{
		const char *word;
		int			what;
	} words[] = {{"box", 0}, {"prism", 1}, {"push", 2}, {"delete", 3}, {"flip", 4}, {"weld", 5}, {"lay", 6}, {"all", 7}, {"undo", 8}, {"redo", 9}, {"ball", 10},
				 {"square", 11}, {"cut", 12}, {"fill", 13}, {"copy", 14}, {"mirror", 15}, {"joined", 16}, {"detach", 17}, {"collapse", 18}, {"hold", 19},
				 {"held", 20}, {"none", 21}, {"inset", 22}, {"smooth", 23}};
	const char *what = Cmd_Argv (1);
	if (!me.active || Cmd_Argc () < 2)
	{
		Con_Printf ("model_edit <what>: with the model editor open, begins changing a shape (shape, or new <name>), does to it what its controls do\n"
					"  (box prism ball square push delete flip weld lay cut fill copy mirror detach collapse hold; all none joined held; undo redo),\n"
					"  sets how (points, triangles, joints, surface <n>, joint <n>, axis <x|y|z|none>), changes it by numbers (move x y z, scale x [y z],\n"
					"  turn <axis> <degrees>, snap <grid>, share <0 to 1>, slide u v, size u [v], choose <surface> <triangle or point>), changes joints\n"
					"  (joint_add, joint_remove, joint_name <name>, joint_move x y z), and ends (save, done, drop).\n"
					"  For a character: character <name> begins one; face add <name>, face remove, face <n>, pose add <line>, pose remove, pose <n>\n");
		return;
	}
	if (!strcmp (what, "character") && Cmd_Argc () == 3)
	{
		UI_SetText (me.new_character, Cmd_Argv (2));
		ME_NewCharacter (NULL, NULL);
	}
	else if ((!strcmp (what, "face") || !strcmp (what, "pose")) && Cmd_Argc () >= 3 && me.is_character)
	{
		/* face add <name>, face remove, pose add <name frame...>, pose remove, face <n>, pose <n> */
		const char *how = Cmd_Argv (2);
		if (!strcmp (how, "add") && Cmd_Argc () >= 4)
		{
			UI_SetText (what[0] == 'f' ? me.chr_add_face : me.chr_add_pose, Cmd_Args () + strlen (what) + 5);
			(what[0] == 'f' ? ME_FaceAdd : ME_PoseAdd) (NULL, NULL);
		}
		else if (!strcmp (how, "remove"))
			(what[0] == 'f' ? ME_FaceRemove : ME_PoseRemove) (NULL, NULL);
		else if (what[0] == 'f')
		{
			me.skin = CLAMP (0, atoi (how), me.character->expression_count - 1);
			ME_ShowSkin ();
		}
		else
		{
			me.motion = CLAMP (0, atoi (how), me.character->motion_count - 1);
			ME_PoseStep (NULL, (void *)(intptr_t)0);
		}
	}
	else if (!strcmp (what, "joint_add"))
		ME_EditJointAdd (NULL, NULL);
	else if (!strcmp (what, "joint_remove"))
		ME_EditJointRemove (NULL, NULL);
	else if (!strcmp (what, "joint_name") && Cmd_Argc () == 3)
	{
		UI_SetText (me.edit_joint_name, Cmd_Argv (2));
		ME_EditJointNameTyped (me.edit_joint_name, NULL);
	}
	else if (!strcmp (what, "joint_move") && Cmd_Argc () == 5 && me.editing && me.joint < me.shape.joint_count)
	{
		const float by[3] = {(float)atof (Cmd_Argv (2)), (float)atof (Cmd_Argv (3)), (float)atof (Cmd_Argv (4))};
		ME_Remember ();
		Mesh_MoveJoint (&me.shape, me.joint, by, UI_IsChecked (me.edit_carry));
		ME_ShowShape ();
	}
	else if (!strcmp (what, "shape"))
		ME_StartEditing (NULL);
	else if (!strcmp (what, "new") && Cmd_Argc () == 3)
	{
		UI_SetText (me.new_name, Cmd_Argv (2));
		ME_EditNew (NULL, NULL);
	}
	else if (!me.editing)
		Con_Printf ("No shape is being changed: model_edit shape, or model_edit new <name>\n");
	else if (!strcmp (what, "save"))
		ME_SaveShape ();
	else if (!strcmp (what, "export"))
		ME_EditExport (NULL, NULL);
	else if (!strcmp (what, "done") || !strcmp (what, "drop"))
		ME_EditDone (NULL, what[1] == 'r' ? (void *)(intptr_t)1 : NULL);
	else if (!strcmp (what, "points") || !strcmp (what, "triangles") || !strcmp (what, "joints"))
		ME_EditMode (NULL, (void *)(intptr_t)(what[0] == 't' ? 1 : what[0] == 'j' ? 2 : 0));
	else if (!strcmp (what, "surface") && Cmd_Argc () == 3)
	{
		me.surface = CLAMP (0, atoi (Cmd_Argv (2)), q_max (me.shape.surface_count - 1, 0));
		ME_ShowShape ();
	}
	else if (!strcmp (what, "joint") && Cmd_Argc () == 3)
	{
		me.joint = atoi (Cmd_Argv (2));
		ME_ShowShape ();
	}
	else if (!strcmp (what, "axis") && Cmd_Argc () == 3)
		me.axis = strchr ("xyz", Cmd_Argv (2)[0]) && Cmd_Argv (2)[0] ? Cmd_Argv (2)[0] - 'x' : -1;
	else if (!strcmp (what, "choose") && Cmd_Argc () == 4)
	{
		const int surface = atoi (Cmd_Argv (2)), index = atoi (Cmd_Argv (3));
		if (surface >= 0 && surface < me.shape.surface_count && index >= 0 && index < (me.by_face ? me.shape.surfaces[surface].triangle_count : me.shape.surfaces[surface].point_count))
		{
			if (me.by_face)
				me.shape.surfaces[surface].triangles[index].chosen = true;
			else
				me.shape.surfaces[surface].points[index].chosen = true;
		}
		ME_ShowShape ();
	}
	else if ((!strcmp (what, "colour") || !strcmp (what, "rough") || !strcmp (what, "metal") || !strcmp (what, "glow")) && me.editing)
	{
		ui_control_t *field = what[0] == 'c' ? me.mat_colour : what[0] == 'r' ? me.mat_rough : what[0] == 'm' ? me.mat_metal : me.mat_glow;
		const int	  which = what[0] == 'c' ? HAS_COLOUR : what[0] == 'r' ? HAS_ROUGHNESS : what[0] == 'm' ? HAS_METALNESS : HAS_GLOW;
		UI_SetText (field, Cmd_Argc () > 2 ? Cmd_Args () + strlen (what) + 1 : "");
		ME_MaterialTyped (field, (void *)(intptr_t)which);
	}
	else if (!strcmp (what, "slide") || !strcmp (what, "size"))
	{
		ui_control_t *field = what[1] == 'l' ? me.edit_slide : me.edit_size;
		UI_SetText (field, Cmd_Args () + strlen (what) + 1);
		(what[1] == 'l' ? ME_EditSlideTyped : ME_EditSizeTyped) (field, NULL);
	}
	else if (!strcmp (what, "move") || !strcmp (what, "scale") || !strcmp (what, "turn") || !strcmp (what, "snap") || !strcmp (what, "share"))
	{
		/* As if typed into the field and entered. */
		ui_control_t *field = what[0] == 'm' ? me.edit_move : what[1] == 'c' ? me.edit_scale : what[0] == 't' ? me.edit_turn : what[1] == 'n' ? me.edit_snap : me.edit_share;
		UI_SetText (field, Cmd_Args () + strlen (what) + 1);
		(what[0] == 'm' ? ME_EditMoveTyped : what[1] == 'c' ? ME_EditScaleTyped : what[0] == 't' ? ME_EditTurnTyped : what[1] == 'n' ? ME_EditSnapTyped : ME_EditShareTyped) (field, NULL);
	}
	else
	{
		for (size_t i = 0; i < countof (words); ++i)
			if (!strcmp (what, words[i].word))
			{
				ME_EditDo (NULL, (void *)(intptr_t)words[i].what);
				return;
			}
		Con_Printf ("model_edit does not know \"%s\"\n", what);
	}
}

void ModelEditor_Init (void)
{
	Cmd_AddCommand ("model_editor", ModelEditor_f);
	Cmd_AddCommand ("model_editor_close", ModelEditor_Close_f);
	Cmd_AddCommand ("model_editor_new", ModelEditor_New_f);
	Cmd_AddCommand ("model_edit", ModelEditor_Edit_f);
}
