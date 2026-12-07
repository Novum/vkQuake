/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "editor_ui.h"
#include "editor_dialogs.h"
#include "q_ctype.h"

#define EDITOR_DIALOG_MAPS 512
#define EDITOR_NAME_MAX	   80
#define EDITOR_PALETTE_ROWS 256

typedef enum { PENDING_NONE, PENDING_NEW, PENDING_OPEN_DIALOG, PENDING_OPEN_NAME } pending_t;
typedef enum { FILE_OPEN, FILE_SAVE } file_mode_t;
typedef enum { CONFIRM_UNSAVED, CONFIRM_REPLACE } confirm_mode_t;

static struct
{
	ui_context_t  *context;
	ui_dialog_t	   file, confirm, shortcuts;
	ui_control_t  *palette, *palette_filter, *palette_list, *shortcut_list;
	const editor_action_t *palette_actions[EDITOR_PALETTE_ROWS];
	int			   palette_count;
	ui_control_t  *name_row, *name_edit, *list, *message, *accept;
	ui_control_t  *confirm_text, *confirm_buttons[3];
	file_mode_t	   file_mode;
	confirm_mode_t confirm_mode;
	/* What to do once unsaved changes have been saved or discarded. Every
	 * command sets or clears this as it starts, so a dialog dismissed with
	 * Escape, which tells nobody, leaves nothing to act on later. */
	pending_t pending;
	char	  pending_name[EDITOR_NAME_MAX];
	/* The Save As dialog is open on behalf of the unsaved-changes prompt. */
	qboolean save_for_pending;
	char	 replace_name[EDITOR_NAME_MAX];
	/* The material browser. material_shown holds the library index of each
	 * cell in the grid; the other two arrays are indexed by library index:
	 * the thumbnail once made, and whether the last draw wanted it. */
	ui_dialog_t	  materials, material_wad;
	ui_control_t *material_search, *material_grid, *material_info, *material_apply;
	ui_control_t *material_wad_path, *material_wad_message, *material_wad_all;
	size_t		 *material_shown, material_shown_count, material_total;
	void		**material_textures;
	qboolean	 *material_wanted;
	/* How the chosen face's material is laid: the five numbers of a map face, and the multiple of its material's light it gives. */
	ui_dialog_t	  alignment;
	ui_control_t *alignment_fields[EDITOR_UI_ALIGNMENT_VALUES], *alignment_message, *alignment_fit;
} dialogs;
/* Labels of the recent-map actions; the action registry keeps the pointers. */
static char recent_labels[EDITOR_RECENT_SLOTS][EDITOR_NAME_MAX];

static const editor_ui_adapter_t *Api (void) { return EditorUI_Adapter (); }
static qboolean Dirty (void) { return Api ()->document_dirty && Api ()->document_dirty (Api ()->context); }
static const char *DocumentName (void)
{
	const char *name = Api ()->document_name ? Api ()->document_name (Api ()->context) : NULL;
	return name ? name : "";
}
static qboolean ValidName (const char *name)
{
	if (!*name || strlen (name) >= EDITOR_NAME_MAX) return false;
	for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) return false;
	return true;
}
static qboolean IsOpen (const ui_dialog_t *dialog) { return dialog->popup && UI_IsVisible (dialog->popup); }
/* One dialog at a time: a command that arrives while one is up is ignored. */
static const char *const alignment_names[EDITOR_UI_ALIGNMENT_VALUES] = {"Shift X", "Shift Y", "Scale X", "Scale Y", "Rotation", "Emission"};
static qboolean AnyOpen (void)
{
	return IsOpen (&dialogs.file) || IsOpen (&dialogs.confirm) || IsOpen (&dialogs.shortcuts) || IsOpen (&dialogs.materials) ||
		IsOpen (&dialogs.material_wad) || IsOpen (&dialogs.alignment) || (dialogs.palette && UI_IsVisible (dialogs.palette));
}

static void ShowFileDialog (file_mode_t mode);

static void RunPending (void)
{
	const editor_ui_adapter_t *api = Api ();
	const pending_t pending = dialogs.pending;
	dialogs.pending = PENDING_NONE; dialogs.save_for_pending = false;
	if (pending == PENDING_NEW) { if (api->document_new) api->document_new (api->context); }
	else if (pending == PENDING_OPEN_DIALOG) ShowFileDialog (FILE_OPEN);
	else if (pending == PENDING_OPEN_NAME) { if (api->document_open) api->document_open (api->context, dialogs.pending_name); }
}
static void CancelPending (void) { dialogs.pending = PENDING_NONE; dialogs.save_for_pending = false; }

static void ShowConfirm (confirm_mode_t mode)
{
	if (!dialogs.context) return;
	char text[160];
	dialogs.confirm_mode = mode;
	if (mode == CONFIRM_UNSAVED)
	{
		q_snprintf (text, sizeof (text), "Save changes to %s?", *DocumentName () ? DocumentName () : "this new map");
		UI_SetText (dialogs.confirm.title, "Unsaved changes");
		UI_SetText (dialogs.confirm_buttons[0], "Save"); UI_SetText (dialogs.confirm_buttons[1], "Discard");
	}
	else
	{
		q_snprintf (text, sizeof (text), "Replace the existing map %s?", dialogs.replace_name);
		UI_SetText (dialogs.confirm.title, "Replace map");
		UI_SetText (dialogs.confirm_buttons[0], "Replace");
	}
	UI_SetText (dialogs.confirm_text, text);
	UI_SetVisible (dialogs.confirm_buttons[1], mode == CONFIRM_UNSAVED);
	UI_OpenPopup (dialogs.confirm.popup, true);
	/* Cancel is the safe default for Enter and Space. */
	UI_Focus (dialogs.context, dialogs.confirm_buttons[2]);
}

static void ShowFileDialog (file_mode_t mode)
{
	const editor_ui_adapter_t *api = Api ();
	if (!dialogs.context) return;
	static const char *names[EDITOR_DIALOG_MAPS];
	const size_t count = api->map_names ? api->map_names (api->context, names, EDITOR_DIALOG_MAPS) : 0;
	dialogs.file_mode = mode;
	UI_SetText (dialogs.file.title, mode == FILE_OPEN ? "Open map" : "Save map as");
	UI_SetText (dialogs.accept, mode == FILE_OPEN ? "Open" : "Save");
	UI_SetVisible (dialogs.name_row, mode == FILE_SAVE);
	UI_SetText (dialogs.name_edit, DocumentName ());
	UI_SetText (dialogs.message, mode == FILE_OPEN && !count ? "There are no maps in this game's maps folder" : "");
	UI_ListClear (dialogs.list);
	for (size_t i = 0; i < count; ++i)
	{
		UI_ListAdd (dialogs.list, names[i]);
		if (!strcmp (names[i], DocumentName ())) UI_ListSelect (dialogs.list, (int)i);
	}
	/* Opening focuses the first control: the name when saving, else the list. */
	UI_OpenPopup (dialogs.file.popup, true);
}

/* Save under a name from the Save As dialog, then carry on with whatever
 * was waiting for the changes to be saved. */
static void SaveAs (const char *name, qboolean overwrite)
{
	const editor_ui_adapter_t *api = Api ();
	if (!api->document_save_as || !api->document_save_as (api->context, name, overwrite))
	{
		UI_SetText (dialogs.message, "The map could not be saved; see the status bar");
		return;
	}
	const qboolean resume = dialogs.save_for_pending;
	UI_ClosePopup (dialogs.file.popup);
	if (resume) RunPending (); else CancelPending ();
}

static void FileAccept (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	const editor_ui_adapter_t *api = Api ();
	if (dialogs.file_mode == FILE_OPEN)
	{
		const int selected = UI_ListSelected (dialogs.list);
		const char *item = selected >= 0 ? UI_ListItem (dialogs.list, (size_t)selected) : NULL;
		if (!item) { UI_SetText (dialogs.message, "Choose a map to open"); return; }
		char name[EDITOR_NAME_MAX]; q_strlcpy (name, item, sizeof (name));
		UI_ClosePopup (dialogs.file.popup);
		if (api->document_open) api->document_open (api->context, name);
		return;
	}
	char name[EDITOR_NAME_MAX];
	if (!ValidName (UI_GetText (dialogs.name_edit)))
	{ UI_SetText (dialogs.message, "Use letters, numbers, _ and - in the name"); return; }
	q_strlcpy (name, UI_GetText (dialogs.name_edit), sizeof (name));
	/* Saving over the map being edited needs no question; another map does. */
	qboolean exists = false;
	for (size_t i = 0; i < UI_ListCount (dialogs.list); ++i) exists |= !strcmp (UI_ListItem (dialogs.list, i), name);
	if (exists && strcmp (name, DocumentName ()))
	{
		q_strlcpy (dialogs.replace_name, name, sizeof (dialogs.replace_name));
		ShowConfirm (CONFIRM_REPLACE);
		return;
	}
	SaveAs (name, false);
}
static void FileCancel (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	UI_ClosePopup (dialogs.file.popup);
}
/* Picking a map in the list while saving proposes its name. */
static void FileSelected (ui_control_t *control, void *user)
{
	(void)user;
	const int selected = UI_ListSelected (control);
	if (dialogs.file_mode == FILE_SAVE && selected >= 0) UI_SetText (dialogs.name_edit, UI_ListItem (control, (size_t)selected));
	UI_SetText (dialogs.message, "");
}

static void ConfirmChoice (ui_control_t *control, void *user)
{
	(void)control;
	const editor_ui_adapter_t *api = Api ();
	const int choice = (int)(intptr_t)user; /* 0 accept, 1 discard, 2 cancel */
	UI_ClosePopup (dialogs.confirm.popup);
	if (dialogs.confirm_mode == CONFIRM_REPLACE)
	{
		if (choice == 0) SaveAs (dialogs.replace_name, true);
		return;
	}
	if (choice == 2) { CancelPending (); return; }
	if (choice == 1) { RunPending (); return; }
	/* Save, then continue only if that worked. A map without a name goes
	 * through Save As, which continues when it has saved. */
	if (api->document_name && !*DocumentName ())
	{
		dialogs.save_for_pending = true;
		ShowFileDialog (FILE_SAVE);
		return;
	}
	if (api->action) api->action (api->context, EDITOR_UI_SAVE);
	if (Dirty ()) CancelPending (); else RunPending ();
}

/* Replace the document, asking first if that would lose changes. */
static void Begin (pending_t pending, const char *name)
{
	if (AnyOpen ()) return;
	dialogs.pending = pending; dialogs.save_for_pending = false;
	q_strlcpy (dialogs.pending_name, name ? name : "", sizeof (dialogs.pending_name));
	if (!Dirty ()) { RunPending (); return; }
	/* Never discard changes just because there is nowhere to ask. */
	if (dialogs.context) ShowConfirm (CONFIRM_UNSAVED);
	else { CancelPending (); EditorUI_SetStatus ("Unsaved changes; save the map first"); }
}
void EditorDialogs_New (void) { Begin (PENDING_NEW, NULL); }
void EditorDialogs_Open (void) { Begin (PENDING_OPEN_DIALOG, NULL); }
void EditorDialogs_OpenRecent (int slot)
{
	if (slot >= 0 && slot < EDITOR_RECENT_SLOTS && *recent_labels[slot]) Begin (PENDING_OPEN_NAME, recent_labels[slot]);
}
void EditorDialogs_Save (void)
{
	const editor_ui_adapter_t *api = Api ();
	if (AnyOpen ()) return;
	CancelPending ();
	if (api->document_name && !*DocumentName () && dialogs.context) ShowFileDialog (FILE_SAVE);
	else if (api->action) api->action (api->context, EDITOR_UI_SAVE);
}
void EditorDialogs_SaveAs (void)
{
	if (AnyOpen ()) return;
	CancelPending ();
	ShowFileDialog (FILE_SAVE);
}
/* ---- Command palette and shortcut list ---- */
void EditorDialogs_ActionTitle (const editor_action_t *action, char *out, size_t size)
{
	/* A recent map's label is just its name. */
	const qboolean recent = !strncmp (action->id, "recent.", 7);
	q_snprintf (out, size, "%s%s%s%s", action->menu ? action->menu : "", action->menu ? ": " : "", recent ? "Open " : "", action->label);
}
qboolean EditorDialogs_DirectInput (size_t index, const char **what, const char **input)
{
	static const char *const controls[][2] = {
		{"Select; drag to move", "Left button"},
		{"Draw a box", "Shift+drag"},
		{"3D view: fly", "W A S D"},
		{"3D view: down and up", "Q E"},
		{"3D view: fly faster", "Shift"},
		{"3D view: look around", "Right or middle drag"},
		{"3D view: forward and back", "Wheel"},
		{"2D views: pan", "Right or middle drag"},
		{"2D views: zoom", "Wheel"},
		{"Cancel a knife cut; close a menu or dialog", "Esc"},
		{"Console", "Shift+Esc"},
	};
	if (index >= countof (controls)) return false;
	*what = controls[index][0]; *input = controls[index][1];
	return true;
}
static void ActionKeys (const editor_action_t *action, char *out, size_t size)
{
	char first[32], second[32];
	EditorUI_FormatShortcut (action, 0, first, sizeof (first)); EditorUI_FormatShortcut (action, 1, second, sizeof (second));
	q_snprintf (out, size, "%s%s%s", first, *second ? ", " : "", second);
}
/* Every word typed must appear somewhere in the title or the identifier. */
static qboolean PaletteMatches (const editor_action_t *action, const char *filter)
{
	char title[160], haystack[224], word[64];
	EditorDialogs_ActionTitle (action, title, sizeof (title));
	q_snprintf (haystack, sizeof (haystack), "%s %s", title, action->id);
	for (char *p = haystack; *p; ++p) *p = (char)q_tolower ((unsigned char)*p);
	while (*filter)
	{
		size_t length = 0;
		while (*filter == ' ') ++filter;
		while (*filter && *filter != ' ') { if (length + 1 < sizeof (word)) word[length++] = (char)q_tolower ((unsigned char)*filter); ++filter; }
		word[length] = 0;
		if (length && !strstr (haystack, word)) return false;
	}
	return true;
}
/* Whether text starts with the filter's first word, ignoring case. An empty
 * filter begins everything, which keeps registration order. */
static qboolean PaletteBegins (const char *text, const char *filter)
{
	while (*filter == ' ') ++filter;
	for (; *filter && *filter != ' '; ++filter, ++text)
		if (q_tolower ((unsigned char)*filter) != q_tolower ((unsigned char)*text)) return false;
	return true;
}
static void PaletteFill (void)
{
	const char *filter = UI_GetText (dialogs.palette_filter);
	UI_ListClear (dialogs.palette_list); dialogs.palette_count = 0;
	/* Matches that begin with what was typed, as "view" begins the View
	 * menu's entries, come before those that merely contain it. */
	for (int pass = 0; pass < 2; ++pass)
		for (size_t i = 0; i < EditorActions_Count () && dialogs.palette_count < EDITOR_PALETTE_ROWS; ++i)
		{
			const editor_action_t *action = EditorActions_Get (i);
			/* Offer what can be run now; the shortcut list shows everything. */
			if (!*action->label || !EditorActions_Enabled (action) || !strcmp (action->id, "help.palette") || !PaletteMatches (action, filter)) continue;
			char title[160], keys[72];
			EditorDialogs_ActionTitle (action, title, sizeof (title)); ActionKeys (action, keys, sizeof (keys));
			if ((PaletteBegins (title, filter) || PaletteBegins (action->label, filter)) != (pass == 0)) continue;
			if (UI_ListAddDetail (dialogs.palette_list, title, keys)) dialogs.palette_actions[dialogs.palette_count++] = action;
		}
	UI_ListSelect (dialogs.palette_list, dialogs.palette_count ? 0 : -1);
}
static void PaletteChanged (ui_control_t *control, void *user) { (void)control; (void)user; PaletteFill (); }
static void PaletteRun (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	const int selected = UI_ListSelected (dialogs.palette_list);
	if (selected < 0 || selected >= dialogs.palette_count) return;
	const editor_action_t *action = dialogs.palette_actions[selected];
	/* Close first, so the action is free to open a dialog of its own. */
	UI_ClosePopup (dialogs.palette);
	EditorActions_Run (action);
}
/* The filter keeps the keyboard focus; these keys work the list from there. */
static bool PaletteKey (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control; (void)user;
	if (event->type != UI_EVENT_KEY_DOWN || !dialogs.palette_count) return false;
	int to = UI_ListSelected (dialogs.palette_list);
	if (event->key == UI_KEY_UP) --to;
	else if (event->key == UI_KEY_DOWN) ++to;
	else if (event->key == UI_KEY_PAGE_UP) to -= 10;
	else if (event->key == UI_KEY_PAGE_DOWN) to += 10;
	else return false;
	UI_ListSelect (dialogs.palette_list, CLAMP (0, to, dialogs.palette_count - 1));
	return true;
}
void EditorDialogs_Palette (void)
{
	if (!dialogs.context || AnyOpen ()) return;
	CancelPending ();
	UI_SetText (dialogs.palette_filter, ""); PaletteFill ();
	UI_OpenPopup (dialogs.palette, true);
}
static void ShortcutsClose (ui_control_t *control, void *user) { (void)control; (void)user; UI_ClosePopup (dialogs.shortcuts.popup); }
void EditorDialogs_Shortcuts (void)
{
	if (!dialogs.context || AnyOpen ()) return;
	CancelPending ();
	UI_ListClear (dialogs.shortcut_list);
	for (size_t i = 0; i < EditorActions_Count (); ++i)
	{
		const editor_action_t *action = EditorActions_Get (i);
		if (!*action->label) continue;
		char title[160], keys[72];
		EditorDialogs_ActionTitle (action, title, sizeof (title)); ActionKeys (action, keys, sizeof (keys));
		UI_ListAddDetail (dialogs.shortcut_list, title, keys);
	}
	const char *what, *input;
	for (size_t i = 0; EditorDialogs_DirectInput (i, &what, &input); ++i) UI_ListAddDetail (dialogs.shortcut_list, what, input);
	UI_OpenPopup (dialogs.shortcuts.popup, true);
}
/* ---- Material browser ---- */
#define EDITOR_BROWSER_CELL_WIDTH  104
#define EDITOR_BROWSER_CELL_HEIGHT 124
static const editor_materials_t *Library (void) { return Api ()->materials ? Api ()->materials (Api ()->context) : NULL; }
static const char *MaterialCurrent (void)
{
	const char *name = Api ()->material_current ? Api ()->material_current (Api ()->context) : NULL;
	return name ? name : "";
}
static void MaterialsForget (void)
{
	free (dialogs.material_shown); free (dialogs.material_textures); free (dialogs.material_wanted);
	dialogs.material_shown = NULL; dialogs.material_textures = NULL; dialogs.material_wanted = NULL;
	dialogs.material_shown_count = dialogs.material_total = 0;
}
/* The library index of the selected cell, or -1. */
static long MaterialSelected (void)
{
	const int cell = UI_ListSelected (dialogs.material_grid);
	return cell >= 0 && (size_t)cell < dialogs.material_shown_count ? (long)dialogs.material_shown[cell] : -1;
}
/* The line under the grid: the selected material in full, where it comes
 * from and its size if known; or how many there are to choose from. */
static void MaterialsDescribe (void)
{
	const editor_materials_t *library = Library ();
	const long index = MaterialSelected ();
	char text[EDITOR_MATERIAL_NAME_MAX + EDITOR_MATERIAL_PATH_MAX + 64];
	if (!library || !library->count) q_strlcpy (text, "No materials found. Put images in the game's textures folder, or WAD files beside its maps.", sizeof (text));
	else if (index < 0)
		q_snprintf (text, sizeof (text), "%u of %u materials", (unsigned)dialogs.material_shown_count, (unsigned)EditorMaterials_Listed (library));
	else
	{
		const editor_material_t *material = &library->items[index];
		char size[32] = "";
		if (material->width) q_snprintf (size, sizeof (size), "   %d x %d", material->width, material->height);
		const char *where = (material->sources & EDITOR_MATERIAL_MTLX) ? material->mtlx :
			(material->sources & EDITOR_MATERIAL_IMAGE) ? material->image :
			material->wad[0] ? material->wad : material->bsp;
		q_snprintf (text, sizeof (text), "%s%s   %s", material->name, size, where);
	}
	if (strcmp (UI_GetText (dialogs.material_info), text)) UI_SetText (dialogs.material_info, text);
}
/* Fill the grid with the materials the search matches. The cell of the
 * current material is selected if it is among them. */
static void MaterialsFill (void)
{
	const editor_materials_t *library = Library ();
	const size_t total = library ? library->count : 0;
	UI_ListClear (dialogs.material_grid); dialogs.material_shown_count = 0;
	if (total != dialogs.material_total)
	{
		/* A different library: the thumbnails belonged to the old one. */
		MaterialsForget ();
		dialogs.material_shown = total ? calloc (total, sizeof (*dialogs.material_shown)) : NULL;
		dialogs.material_textures = total ? calloc (total, sizeof (*dialogs.material_textures)) : NULL;
		dialogs.material_wanted = total ? calloc (total, sizeof (*dialogs.material_wanted)) : NULL;
		if (total && (!dialogs.material_shown || !dialogs.material_textures || !dialogs.material_wanted)) { MaterialsForget (); MaterialsDescribe (); return; }
		dialogs.material_total = total;
	}
	const size_t matched = total ? EditorMaterials_Filter (library, UI_GetText (dialogs.material_search), dialogs.material_shown, total) : 0;
	const char *current = MaterialCurrent ();
	int selected = -1;
	for (size_t i = 0; i < matched; ++i)
	{
		/* A cell shows the name without its folders; the line below has it whole. */
		const char *name = library->items[dialogs.material_shown[i]].name, *slash = strrchr (name, '/');
		if (!UI_ListAddImage (dialogs.material_grid, slash ? slash + 1 : name, (int)dialogs.material_shown[i] + 1)) break;
		if (!strcmp (name, current)) selected = (int)i;
		++dialogs.material_shown_count;
	}
	UI_ListSelect (dialogs.material_grid, selected);
	MaterialsDescribe ();
}
static void MaterialsSearched (ui_control_t *control, void *user) { (void)control; (void)user; MaterialsFill (); }
/* Selecting a cell makes its material the current one straight away. */
static void MaterialsPicked (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	const long index = MaterialSelected ();
	const editor_materials_t *library = Library ();
	if (index >= 0 && library && Api ()->material_set_current) Api ()->material_set_current (Api ()->context, library->items[index].name);
	MaterialsDescribe ();
}
/* Close the browser on the selected material. apply also puts it on what
 * is selected in the scene, when there is something it can go on. */
static void MaterialsFinish (qboolean apply)
{
	/* Enter in the search with nothing picked takes the first match. */
	if (UI_ListSelected (dialogs.material_grid) < 0 && dialogs.material_shown_count) UI_ListSelect (dialogs.material_grid, 0);
	if (MaterialSelected () < 0) return;
	MaterialsPicked (NULL, NULL);
	char message[EDITOR_MATERIAL_NAME_MAX + 16];
	q_snprintf (message, sizeof (message), "Material: %s", MaterialCurrent ());
	UI_ClosePopup (dialogs.materials.popup);
	/* Applying says what it did, or why not; otherwise name the material. */
	if (!apply || !EditorUI_CanApplyMaterial ()) EditorUI_SetStatus (message);
	else EditorUI_ApplyMaterial ();
}
static void MaterialsUse (ui_control_t *control, void *user) { (void)control; (void)user; MaterialsFinish (false); }
static void MaterialsApply (ui_control_t *control, void *user) { (void)control; (void)user; MaterialsFinish (true); }
static void MaterialsClose (ui_control_t *control, void *user) { (void)control; (void)user; UI_ClosePopup (dialogs.materials.popup); }
static void MaterialsRescan (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	if (Api ()->materials_rescan) Api ()->materials_rescan (Api ()->context);
	/* The library may have the same number of materials and still be new. */
	MaterialsForget ();
	MaterialsFill ();
}
/* Export the chosen image materials into a WAD. The dialog starts at the
 * editor's own defaults WAD, the usual place to add one for every map. */
static void MaterialsWadOpen (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	char path[MAX_OSPATH] = "";
	if (!dialogs.context || !Api ()->material_export_wad) return;
	if (!Api ()->material_wad_default || !Api ()->material_wad_default (Api ()->context, path, sizeof (path)))
		q_strlcpy (path, "editor_defaults.wad", sizeof (path));
	UI_SetText (dialogs.material_wad_path, path);
	UI_SetText (dialogs.material_wad_message, "Merge keeps the file's other materials; Export replaces it.");
	UI_SetChecked (dialogs.material_wad_all, MaterialSelected () < 0);
	UI_OpenPopup (dialogs.material_wad.popup, true);
	UI_Focus (dialogs.context, dialogs.material_wad_path);
}
static void MaterialsWadRun (ui_control_t *control, void *user)
{
	(void)control;
	char message[512] = "";
	const qboolean merge = (qboolean)(intptr_t)user;
	const long index = MaterialSelected ();
	if (!Api ()->material_export_wad) return;
	if (Api ()->material_export_wad (Api ()->context, UI_GetText (dialogs.material_wad_path), (int)index,
		UI_IsChecked (dialogs.material_wad_all), merge, message, sizeof (message)))
	{
		/* The adapter rescanned, so the grid's indices and pictures are new. */
		MaterialsForget ();
		MaterialsFill ();
	}
	UI_SetText (dialogs.material_wad_message, message);
	UI_Focus (dialogs.context, dialogs.material_wad_path);
}
static void MaterialsWadExport (ui_control_t *control, void *user) { MaterialsWadRun (control, (void *)(intptr_t)0); }
static void MaterialsWadMerge (ui_control_t *control, void *user) { MaterialsWadRun (control, (void *)(intptr_t)1); }
static void MaterialsWadClose (ui_control_t *control, void *user) { (void)control; (void)user; UI_ClosePopup (dialogs.material_wad.popup); }
/* Down from the search moves into the grid. */
static bool MaterialsSearchKey (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control; (void)user;
	if (event->type != UI_EVENT_KEY_DOWN || event->key != UI_KEY_DOWN || !dialogs.material_shown_count) return false;
	UI_Focus (dialogs.context, dialogs.material_grid);
	if (UI_ListSelected (dialogs.material_grid) < 0) { UI_ListSelect (dialogs.material_grid, 0); MaterialsPicked (NULL, NULL); }
	return true;
}
void EditorDialogs_Materials (void)
{
	if (!dialogs.context || AnyOpen () || !Api ()->materials) return;
	CancelPending ();
	UI_SetText (dialogs.material_search, ""); MaterialsFill ();
	/* Apply is for a selection the material can go on. */
	UI_SetEnabled (dialogs.material_apply, EditorUI_CanApplyMaterial ());
	UI_OpenPopup (dialogs.materials.popup, true); /* the search, as the first control, takes the keyboard */
}
/* Show the face's alignment as it now is, which is what an accepted change
 * became: a turn within one whole turn, a scale of nothing as one. */
static void AlignmentShow (void)
{
	double alignment[EDITOR_UI_ALIGNMENT_VALUES];
	EditorUI_FaceAlignment (alignment);
	for (int i = 0; i < EDITOR_UI_ALIGNMENT_VALUES; ++i)
	{
		char text[32]; q_snprintf (text, sizeof (text), "%.9g", alignment[i]);
		UI_SetText (dialogs.alignment_fields[i], text);
	}
}
/* After a command the face has taken or refused: the document's reason if it was refused. */
static void AlignmentDone (qboolean changed)
{
	UI_SetText (dialogs.alignment_message, changed ? "" : EditorUI_GetStatus ());
	if (changed) AlignmentShow ();
}
static void AlignmentApply (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	double alignment[EDITOR_UI_ALIGNMENT_VALUES];
	for (int i = 0; i < EDITOR_UI_ALIGNMENT_VALUES; ++i)
	{
		const char *text = UI_GetText (dialogs.alignment_fields[i]);
		char	   *end;
		alignment[i] = strtod (text, &end);
		while (*end == ' ') ++end;
		if (end == text || *end)
		{
			char message[64]; q_snprintf (message, sizeof (message), "%s is not a number", alignment_names[i]);
			UI_SetText (dialogs.alignment_message, message); UI_Focus (dialogs.context, dialogs.alignment_fields[i]);
			return;
		}
	}
	AlignmentDone (EditorUI_SetFaceAlignment (alignment));
}
static void AlignmentFit (ui_control_t *control, void *user) { (void)control; (void)user; AlignmentDone (EditorUI_FitFace ()); }
static void AlignmentReset (ui_control_t *control, void *user)
{
	(void)control; (void)user;
	static const double none[EDITOR_UI_ALIGNMENT_VALUES] = {0, 0, 1, 1, 0, 1};
	AlignmentDone (EditorUI_SetFaceAlignment (none));
}
static void AlignmentClose (ui_control_t *control, void *user) { (void)control; (void)user; UI_ClosePopup (dialogs.alignment.popup); }
void EditorDialogs_Alignment (void)
{
	if (!dialogs.context || AnyOpen () || !EditorUI_CanAlignFace ()) return;
	CancelPending ();
	AlignmentShow (); UI_SetText (dialogs.alignment_message, "");
	UI_SetEnabled (dialogs.alignment_fit, EditorUI_CanFitFace ());
	UI_OpenPopup (dialogs.alignment.popup, true); /* the first field takes the keyboard */
}
void *EditorDialogs_MaterialTexture (int image)
{
	if (image < 1 || (size_t)image > dialogs.material_total || !dialogs.material_wanted) return NULL;
	dialogs.material_wanted[image - 1] = true;
	return dialogs.material_textures[image - 1];
}
const char *EditorDialogs_RecentLabel (int slot)
{
	return slot >= 0 && slot < EDITOR_RECENT_SLOTS ? recent_labels[slot] : "";
}

qboolean EditorDialogs_Create (ui_context_t *context)
{
	EditorDialogs_Reset ();
	if (!context || !UI_AddDialog (UI_Root (context), "Open map", 380, 320, &dialogs.file) ||
		!UI_AddDialog (UI_Root (context), "Unsaved changes", 360, 92, &dialogs.confirm)) return false;
	dialogs.name_row = UI_Add (dialogs.file.body, UI_HBOX, "");
	ui_control_t *label = dialogs.name_row ? UI_Add (dialogs.name_row, UI_LABEL, "Name:") : NULL;
	dialogs.name_edit = dialogs.name_row ? UI_Add (dialogs.name_row, UI_LINE_EDIT, "") : NULL;
	dialogs.list = UI_Add (dialogs.file.body, UI_LIST, "");
	dialogs.message = UI_Add (dialogs.file.body, UI_LABEL, "");
	dialogs.accept = UI_AddDialogButton (&dialogs.file, "Open", FileAccept, NULL);
	ui_control_t *cancel = UI_AddDialogButton (&dialogs.file, "Cancel", FileCancel, NULL);
	dialogs.confirm_text = UI_Add (dialogs.confirm.body, UI_LABEL, "");
	static const char *const choices[3] = {"Save", "Discard", "Cancel"};
	for (int i = 0; i < 3; ++i) dialogs.confirm_buttons[i] = UI_AddDialogButton (&dialogs.confirm, choices[i], ConfirmChoice, (void *)(intptr_t)i);
	if (!label || !dialogs.name_edit || !dialogs.list || !dialogs.message || !dialogs.accept || !cancel || !dialogs.confirm_text ||
		!dialogs.confirm_buttons[0] || !dialogs.confirm_buttons[1] || !dialogs.confirm_buttons[2]) return false;
	UI_SetPadding (dialogs.name_row, 0); UI_SetSpacing (dialogs.name_row, 6);
	UI_SetExpand (dialogs.name_edit, true, false); UI_SetExpand (dialogs.list, false, true);
	UI_SetSpacing (dialogs.file.body, 6);
	UI_SetAction (dialogs.name_edit, FileAccept, NULL);
	UI_SetAction (dialogs.list, FileAccept, NULL); UI_SetChanged (dialogs.list, FileSelected, NULL);
	/* The palette: a filter over a list, near the top of the window. */
	dialogs.palette = UI_Add (UI_Root (context), UI_POPUP, "");
	ui_control_t *column = dialogs.palette ? UI_Add (dialogs.palette, UI_VBOX, "") : NULL;
	dialogs.palette_filter = column ? UI_Add (column, UI_LINE_EDIT, "") : NULL;
	dialogs.palette_list = column ? UI_Add (column, UI_LIST, "") : NULL;
	if (!dialogs.palette_filter || !dialogs.palette_list) return false;
	UI_SetRect (dialogs.palette, (ui_edges_t){0.5f, 0, 0.5f, 0}, (ui_edges_t){-230, 56, 230, 56 + 300});
	UI_SetPadding (dialogs.palette, 0);
	UI_SetRect (column, (ui_edges_t){0, 0, 1, 1}, (ui_edges_t){8, 8, -8, -8});
	UI_SetPadding (column, 0); UI_SetSpacing (column, 6);
	UI_SetExpand (dialogs.palette_list, false, true);
	/* Only the filter takes the focus; the list is worked through it. */
	UI_SetFocusable (dialogs.palette_list, false);
	UI_SetChanged (dialogs.palette_filter, PaletteChanged, NULL); UI_SetAction (dialogs.palette_filter, PaletteRun, NULL);
	UI_SetEvent (dialogs.palette_filter, PaletteKey, NULL);
	UI_SetAction (dialogs.palette_list, PaletteRun, NULL);
	if (!UI_AddDialog (UI_Root (context), "Keyboard shortcuts", 440, 440, &dialogs.shortcuts)) return false;
	dialogs.shortcut_list = UI_Add (dialogs.shortcuts.body, UI_LIST, "");
	if (!dialogs.shortcut_list || !UI_AddDialogButton (&dialogs.shortcuts, "Close", ShortcutsClose, NULL)) return false;
	UI_SetExpand (dialogs.shortcut_list, false, true);
	/* The material browser: a search, the grid, and a line about the selection. */
	if (!UI_AddDialog (UI_Root (context), "Materials", 700, 520, &dialogs.materials)) return false;
	ui_control_t *search_row = UI_Add (dialogs.materials.body, UI_HBOX, "");
	ui_control_t *search_label = search_row ? UI_Add (search_row, UI_LABEL, "Search:") : NULL;
	dialogs.material_search = search_row ? UI_Add (search_row, UI_LINE_EDIT, "") : NULL;
	dialogs.material_grid = UI_Add (dialogs.materials.body, UI_LIST, "");
	dialogs.material_info = UI_Add (dialogs.materials.body, UI_LABEL, "");
	if (!search_label || !dialogs.material_search || !dialogs.material_grid || !dialogs.material_info ||
		!UI_AddDialogButton (&dialogs.materials, "Export WAD...", MaterialsWadOpen, NULL) ||
		!UI_AddDialogButton (&dialogs.materials, "Rescan", MaterialsRescan, NULL) ||
		!(dialogs.material_apply = UI_AddDialogButton (&dialogs.materials, "Apply", MaterialsApply, NULL)) ||
		!UI_AddDialogButton (&dialogs.materials, "Use", MaterialsUse, NULL) ||
		!UI_AddDialogButton (&dialogs.materials, "Close", MaterialsClose, NULL)) return false;
	UI_SetPadding (search_row, 0); UI_SetSpacing (search_row, 6); UI_SetSpacing (dialogs.materials.body, 6);
	UI_SetExpand (dialogs.material_search, true, false); UI_SetExpand (dialogs.material_grid, false, true);
	UI_ListSetGrid (dialogs.material_grid, EDITOR_BROWSER_CELL_WIDTH, EDITOR_BROWSER_CELL_HEIGHT);
	UI_SetChanged (dialogs.material_search, MaterialsSearched, NULL); UI_SetAction (dialogs.material_search, MaterialsApply, NULL);
	UI_SetEvent (dialogs.material_search, MaterialsSearchKey, NULL);
	UI_SetChanged (dialogs.material_grid, MaterialsPicked, NULL); UI_SetAction (dialogs.material_grid, MaterialsApply, NULL);
	/* Exporting image materials to a WAD, with the editor defaults as the
	 * default target. Merge keeps that WAD's other lumps. */
	if (!UI_AddDialog (UI_Root (context), "Export materials as WAD", 620, 196, &dialogs.material_wad)) return false;
	ui_control_t *wad_row = UI_Add (dialogs.material_wad.body, UI_HBOX, "");
	ui_control_t *wad_label = wad_row ? UI_Add (wad_row, UI_LABEL, "File:") : NULL;
	dialogs.material_wad_path = wad_row ? UI_Add (wad_row, UI_LINE_EDIT, "") : NULL;
	dialogs.material_wad_all = UI_Add (dialogs.material_wad.body, UI_CHECKBOX, "All image materials");
	dialogs.material_wad_message = UI_Add (dialogs.material_wad.body, UI_LABEL, "");
	if (!wad_label || !dialogs.material_wad_path || !dialogs.material_wad_all || !dialogs.material_wad_message ||
		!UI_AddDialogButton (&dialogs.material_wad, "Export", MaterialsWadExport, NULL) ||
		!UI_AddDialogButton (&dialogs.material_wad, "Merge", MaterialsWadMerge, NULL) ||
		!UI_AddDialogButton (&dialogs.material_wad, "Cancel", MaterialsWadClose, NULL)) return false;
	UI_SetPadding (wad_row, 0); UI_SetSpacing (wad_row, 6); UI_SetSpacing (dialogs.material_wad.body, 6);
	UI_SetExpand (dialogs.material_wad_path, true, false);
	UI_SetAction (dialogs.material_wad_path, MaterialsWadExport, NULL);
	/* Face alignment: six numbers, each on a row of its own. */
	if (!UI_AddDialog (UI_Root (context), "Face alignment", 340, 268, &dialogs.alignment)) return false;
	for (int i = 0; i < EDITOR_UI_ALIGNMENT_VALUES; ++i)
	{
		ui_control_t *row = UI_Add (dialogs.alignment.body, UI_HBOX, "");
		ui_control_t *name = row ? UI_Add (row, UI_LABEL, alignment_names[i]) : NULL;
		dialogs.alignment_fields[i] = row ? UI_Add (row, UI_LINE_EDIT, "") : NULL;
		if (!name || !dialogs.alignment_fields[i]) return false;
		UI_SetPadding (row, 0); UI_SetSpacing (row, 6);
		UI_SetMinSize (name, 64, 0); UI_SetExpand (dialogs.alignment_fields[i], true, false);
		UI_SetAction (dialogs.alignment_fields[i], AlignmentApply, NULL);
	}
	dialogs.alignment_message = UI_Add (dialogs.alignment.body, UI_LABEL, "");
	if (!dialogs.alignment_message || !(dialogs.alignment_fit = UI_AddDialogButton (&dialogs.alignment, "Fit", AlignmentFit, NULL)) ||
		!UI_AddDialogButton (&dialogs.alignment, "Reset", AlignmentReset, NULL) ||
		!UI_AddDialogButton (&dialogs.alignment, "Apply", AlignmentApply, NULL) ||
		!UI_AddDialogButton (&dialogs.alignment, "Close", AlignmentClose, NULL)) return false;
	UI_SetSpacing (dialogs.alignment.body, 6);
	dialogs.context = context;
	return true;
}
void EditorDialogs_Reset (void)
{
	MaterialsForget ();
	memset (&dialogs, 0, sizeof (dialogs));
}
void EditorDialogs_Update (void)
{
	const editor_ui_adapter_t *api = Api ();
	const char *names[EDITOR_RECENT_SLOTS];
	const size_t count = api->recent_maps ? api->recent_maps (api->context, names, EDITOR_RECENT_SLOTS) : 0;
	for (size_t i = 0; i < EDITOR_RECENT_SLOTS; ++i)
	{
		const char *name = i < count && names[i] ? names[i] : "";
		if (strcmp (recent_labels[i], name)) q_strlcpy (recent_labels[i], name, sizeof (recent_labels[i]));
	}
	/* The pictures the browser's last draw wanted and did not have. The
	 * session makes a few each frame, so the rest stay wanted. */
	if (api->material_thumbnail)
		for (size_t i = 0; i < dialogs.material_total; ++i)
		{
			if (dialogs.material_wanted[i] && !dialogs.material_textures[i]) dialogs.material_textures[i] = api->material_thumbnail (api->context, i);
			dialogs.material_wanted[i] = false;
		}
}
