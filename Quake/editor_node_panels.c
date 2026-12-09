/* SPDX-License-Identifier: GPL-2.0-or-later */
/* See editor_node_panels.h. */
#include "editor_node_panels.h"
#include "editor_node_fields.h"
#include "editor_node_inspector.h"
#include "editor_node_ui.h"
#include "editor_script.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NP_FIELDS	  128
#define NP_ROWS		  256
#define NP_CARDS	  40
#define NP_MENU_ITEMS 320
#define NP_BUTTONS	  64
#define NP_SIGNATURE  8192
#define NP_FOLD		  (EDITOR_COMP_COUNT + EDITOR_SCRIPT_MAX)

/* Sizes, in interface units. */
#define NP_TITLE_HEIGHT 24.0f
#define NP_HEADER_HEIGHT 22.0f
#define NP_ROW_HEIGHT	 20.0f
#define NP_LABEL_WIDTH	 86.0f
#define NP_TREE_ROW		 18.0f
#define NP_INDENT		 12.0f

/* The look: flat dark greys, a thin darker border, one accent. */
static const ui_color_t np_title_bg = {0.19f, 0.19f, 0.20f, 1}, np_header_bg = {0.25f, 0.25f, 0.26f, 1}, np_header_hover = {0.29f, 0.29f, 0.30f, 1};
static const ui_color_t np_body_bg = {0.21f, 0.21f, 0.22f, 1}, np_border = {0.11f, 0.11f, 0.12f, 1}, np_text = {0.86f, 0.86f, 0.87f, 1};
static const ui_color_t np_dim = {0.58f, 0.59f, 0.61f, 1}, np_accent = {0.17f, 0.42f, 0.74f, 1}, np_accent_light = {0.33f, 0.58f, 0.92f, 1};
static const ui_color_t np_button = {0.32f, 0.32f, 0.34f, 1}, np_button_hover = {0.38f, 0.38f, 0.40f, 1};
static const ui_color_t np_row_hover = {0.26f, 0.26f, 0.28f, 1}, np_axis[3] = {{0.84f, 0.32f, 0.29f, 1}, {0.44f, 0.72f, 0.29f, 1}, {0.29f, 0.53f, 0.91f, 1}};
static const ui_color_t np_danger = {0.80f, 0.36f, 0.33f, 1};

typedef enum { NP_TEXT, NP_NUMBER, NP_VECTOR, NP_DROPDOWN, NP_CHECK } np_kind_t;

typedef struct
{
	np_kind_t		 kind;
	ui_control_t	*edit, *handle, *button; /* the text box, the scrub handle, a dropdown's button or the checkbox */
	char			 key[96];
	int				 part, parts;
	float			 speed; /* per unit of drag */
	editor_node_id_t node;
	char			 start[160]; /* the text when the field was entered */
	bool			 entered, cancel;
	const char *const *options;
} np_field_t;

typedef void (*np_choice_fn) (int index, const char *text);
typedef struct
{
	np_choice_fn fn;
	int			 index;
	char		 text[EDITOR_NODE_PANELS_PATH];
} np_choice_t;

typedef struct
{
	ui_control_t *control;
	char		  name[48];
	char		  label[32];
	int			  value; /* what it acts on */
	bool		  danger;
	ui_action_fn  action;
	bool		  pressed;
} np_button_t;

static struct
{
	bool					  built;
	editor_node_panels_host_t host;
	ui_control_t			 *hierarchy, *inspector;
	ui_control_t			 *tree_scroll, *tree, *tree_back;
	ui_control_t			 *insp_scroll, *content;
	ui_control_t			 *menu;
	np_choice_t				  choices[NP_MENU_ITEMS];
	ui_control_t			 *menu_items[NP_MENU_ITEMS];
	int						  choice_count;
	np_field_t				  fields[NP_FIELDS];
	int						  field_count;
	np_button_t				  buttons[NP_BUTTONS];
	int						  button_count;
	struct
	{
		ui_control_t	*row;
		editor_node_id_t id;
		int				 depth;
		bool			 parent_of_any;
	} rows[NP_ROWS];
	int				 row_count;
	const char		*card_titles[NP_CARDS];
	char			 card_title_text[NP_CARDS][32];
	ui_control_t	*card_headers[NP_CARDS];
	int				 card_count;
	char			 tree_signature[NP_SIGNATURE], card_signature[4096];
	bool			 folded[NP_FOLD];
	char			 script_fold_name[EDITOR_SCRIPT_MAX][EDITOR_SCRIPT_NAME];
	int				 script_fold_count;
	/* a drag in the Hierarchy */
	editor_node_id_t press_node, drop_node;
	float			 press_x, press_y;
	bool			 dragging, drop_top;
	/* a scrub */
	int	   scrub;
	float  scrub_x, scrub_values[3];
	char  *scrub_before;
	bool   scrub_moved;
	editor_node_id_t context_node;
	/* the Inspector's tabs: which is lit, and where each was drawn */
	ui_control_t *insp_title;
	int			  tab;
	float		  tab_x[2], tab_w[2];
} np = {.scrub = -1};

/* ---- small helpers ---- */

static editor_document_t *Doc (void) { return EditorNodeUI_Document (); }
static editor_node_t	 *Selected (void)
{
	const editor_node_id_t id = EditorNodeInspector_Selected ();
	return id != EDITOR_NODE_NONE ? EditorNode_Get (Doc (), id) : NULL;
}
static void Status (const char *text)
{
	if (np.host.status) np.host.status (np.host.user, text);
}
static float LineHeight (void) { return np.host.line_height ? np.host.line_height (np.host.user) : 12; }
static float TextWidth (const char *text) { return np.host.text_width ? np.host.text_width (np.host.user, text) : 7.0f * (float)strlen (text); }
static void	 Fill (ui_rect_t r, ui_rect_t clip, ui_color_t color)
{
	if (np.host.rect && r.width > 0 && r.height > 0) np.host.rect (np.host.user, r, clip, color);
}
static void Text (float x, float y, const char *text, ui_rect_t clip, ui_color_t color)
{
	if (np.host.text && text && *text) np.host.text (np.host.user, x, y, text, clip, color);
}
static void TextMiddle (float x, ui_rect_t r, const char *text, ui_rect_t clip, ui_color_t color)
{
	Text (x, r.y + floorf ((r.height - LineHeight ()) * 0.5f), text, clip, color);
}
static void Outline (ui_rect_t r, ui_rect_t clip, ui_color_t color)
{
	Fill ((ui_rect_t){r.x, r.y, r.width, 1}, clip, color);
	Fill ((ui_rect_t){r.x, r.y + r.height - 1, r.width, 1}, clip, color);
	Fill ((ui_rect_t){r.x, r.y, 1, r.height}, clip, color);
	Fill ((ui_rect_t){r.x + r.width - 1, r.y, 1, r.height}, clip, color);
}
/* A small triangle pointing down (open) or right (folded), `size` across. */
static void Arrow (float x, float y, float size, bool down, ui_rect_t clip, ui_color_t color)
{
	const int half = (int)(size * 0.5f);
	for (int i = 0; i <= half; ++i)
	{
		if (down) Fill ((ui_rect_t){x + i, y + i, size - 2 * i, 1}, clip, color);
		else Fill ((ui_rect_t){x + i, y + i, 1, size - 2 * i}, clip, color);
	}
}
static bool Contains (ui_rect_t r, float x, float y) { return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height; }

/* The tokens of a field's text, split on spaces, at most max; how many. */
static int Split (const char *text, char tokens[][48], int max)
{
	int count = 0;
	while (*text && count < max)
	{
		while (*text == ' ') ++text;
		if (!*text) break;
		size_t length = 0;
		while (text[length] && text[length] != ' ') ++length;
		const size_t keep = length < 47 ? length : 47;
		memcpy (tokens[count], text, keep);
		tokens[count++][keep] = 0;
		text += length;
	}
	return count;
}
/* A number as it is shown: short, without trailing zeros. */
static void Shown (const char *full, char *out, size_t size)
{
	char	   *end;
	const double value = strtod (full, &end);
	if (end == full || *end) { snprintf (out, size, "%s", full); return; }
	snprintf (out, size, "%.6g", fabs (value) < 5e-7 ? 0.0 : value);
}
static bool GetField (const char *key, editor_node_id_t node, char *out, size_t size)
{
	return EditorNodeFields_Get (Doc (), node, key, out, size);
}
/* What the field's box shows now. */
static void FieldText (const np_field_t *f, char *out, size_t size)
{
	char value[256];
	out[0] = 0;
	if (!GetField (f->key, f->node, value, sizeof (value))) return;
	if (f->kind == NP_VECTOR || f->kind == NP_NUMBER)
	{
		char tokens[3][48];
		const int n = Split (value, tokens, 3);
		if (f->part < n) Shown (tokens[f->part], out, size);
		return;
	}
	size_t length = strlen (value);
	if (length >= size) length = size - 1;
	memcpy (out, value, length);
	out[length] = 0;
}

/* ---- the menu: one, refilled for each use ---- */

static void MenuChosen (ui_control_t *control, void *user)
{
	(void)control;
	const int slot = (int)(intptr_t)user;
	if (slot < 0 || slot >= np.choice_count || !np.choices[slot].fn) return;
	np_choice_t choice = np.choices[slot];
	choice.fn (choice.index, choice.text);
}
static void MenuBegin (void)
{
	if (!np.menu) return;
	for (int i = 0; i < np.choice_count; ++i)
		if (np.menu_items[i]) UI_Remove (np.menu_items[i]);
	np.choice_count = 0;
}
static void MenuItem (const char *label, np_choice_fn fn, int index, const char *text, bool enabled)
{
	if (!np.menu || np.choice_count >= NP_MENU_ITEMS) return;
	ui_control_t *item = UI_Add (np.menu, fn ? UI_MENU_ITEM : UI_SEPARATOR, fn ? label : "");
	if (!item) return;
	const int slot = np.choice_count++;
	np.menu_items[slot] = item;
	np.choices[slot] = (np_choice_t){fn, index, ""};
	snprintf (np.choices[slot].text, sizeof (np.choices[slot].text), "%s", text ? text : label);
	if (fn)
	{
		UI_SetPadding (item, 4);
		UI_SetSpacing (item, 4);
		UI_SetAction (item, MenuChosen, (void *)(intptr_t)slot);
		UI_SetEnabled (item, enabled);
	}
}
static void MenuSeparator (void) { MenuItem ("", NULL, 0, NULL, true); }
static void MenuOpen (float x, float y)
{
	if (np.menu && np.choice_count) UI_OpenMenuAt (np.menu, x, y);
}

/* ---- buttons drawn in the panels' own look ---- */

static void ButtonDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	const np_button_t *b = &np.buttons[(intptr_t)user];
	const bool		   hover = UI_GetHover (UI_GetContext (control)) == control;
	const bool		   flat = !strncmp (b->name, "remove:", 7); /* sits on a card's header */
	if (!flat || hover) Fill (rect, clip, hover ? np_button_hover : np_button);
	if (!flat) Outline (rect, clip, np_border);
	const float w = TextWidth (b->label);
	TextMiddle (rect.x + floorf ((rect.width - w) * 0.5f), rect, b->label, clip, b->danger ? np_danger : np_text);
}
/* Buttons are drawn wholly here, so they are custom controls that act on a
 * left click released over them. */
static bool ButtonEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	np_button_t *b = &np.buttons[(intptr_t)user];
	if (event->button != 1) return false;
	if (event->type == UI_EVENT_MOUSE_DOWN) { b->pressed = true; return true; }
	if (event->type != UI_EVENT_MOUSE_UP) return false;
	const bool was = b->pressed;
	b->pressed = false;
	const ui_rect_t r = UI_GetRect (control);
	if (was && event->x >= r.x && event->y >= r.y && event->x < r.x + r.width && event->y < r.y + r.height && b->action)
		b->action (control, user);
	return true;
}
static np_button_t *AddButton (ui_control_t *parent, const char *name, const char *label, ui_action_fn action, int value)
{
	if (np.button_count >= NP_BUTTONS) return NULL;
	ui_control_t *control = UI_Add (parent, UI_CUSTOM, "");
	if (!control) return NULL;
	np_button_t *b = &np.buttons[np.button_count];
	*b = (np_button_t){control, "", "", value, false, action, false};
	snprintf (b->name, sizeof (b->name), "%s", name);
	snprintf (b->label, sizeof (b->label), "%s", label);
	UI_SetDraw (control, ButtonDraw, (void *)(intptr_t)np.button_count);
	UI_SetEvent (control, ButtonEvent, (void *)(intptr_t)np.button_count);
	UI_SetMouseFilter (control, UI_MOUSE_STOP);
	UI_SetPadding (control, 3);
	++np.button_count;
	return b;
}

/* ---- committing an edit ---- */

static void Said (bool ok, const char *key, const char *error, const char *note)
{
	char message[256];
	if (!ok) { Status (error); return; }
	if (*note) snprintf (message, sizeof (message), "%s set (%s)", key, note);
	else snprintf (message, sizeof (message), "%s set", key);
	Status (message);
}
/* The field's whole text with one part replaced. */
static void Composed (const np_field_t *f, const char *part_text, char *out, size_t size)
{
	if (f->parts <= 1) { snprintf (out, size, "%s", part_text); return; }
	char value[256], tokens[3][48];
	value[0] = 0;
	GetField (f->key, f->node, value, sizeof (value));
	const int n = Split (value, tokens, 3);
	for (int i = n; i < 3; ++i) snprintf (tokens[i], sizeof (tokens[i]), "0");
	snprintf (tokens[f->part], sizeof (tokens[f->part]), "%.47s", part_text);
	if (f->parts == 2) snprintf (out, size, "%s %s", tokens[0], tokens[1]);
	else snprintf (out, size, "%s %s %s", tokens[0], tokens[1], tokens[2]);
}
static bool Commit (np_field_t *f, const char *text)
{
	char value[256], error[160] = "", note[96] = "";
	Composed (f, text, value, sizeof (value));
	const bool ok = EditorNodeUI_SetField (f->node, f->key, value, error, sizeof (error), note, sizeof (note));
	Said (ok, f->key, error, note);
	return ok;
}
static void EditAction (ui_control_t *control, void *user)
{
	np_field_t *f = &np.fields[(intptr_t)user];
	if (Commit (f, UI_GetText (control)))
	{
		snprintf (f->start, sizeof (f->start), "%s", UI_GetText (control));
		f->entered = false;
		UI_Focus (UI_GetContext (control), NULL);
	}
}
static bool EditEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	np_field_t *f = &np.fields[(intptr_t)user];
	if (event->type == UI_EVENT_FOCUS_IN)
	{
		snprintf (f->start, sizeof (f->start), "%s", UI_GetText (control));
		f->entered = true;
		f->cancel = false;
	}
	else if (event->type == UI_EVENT_FOCUS_OUT && f->entered)
	{
		f->entered = false;
		/* Leaving a field commits what was typed, unless Escape gave it up. */
		if (!f->cancel && strcmp (UI_GetText (control), f->start)) Commit (f, UI_GetText (control));
		f->cancel = false;
		char shown[160];
		FieldText (f, shown, sizeof (shown));
		UI_SetText (control, shown);
	}
	return false;
}

/* ---- scrubbing: a drag on a number's label ---- */

static bool ScrubEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control;
	const int index = (int)(intptr_t)user;
	np_field_t *f = &np.fields[index];
	if (event->type == UI_EVENT_MOUSE_DOWN && event->button == 1)
	{
		char value[256], tokens[3][48];
		if (!GetField (f->key, f->node, value, sizeof (value))) return true;
		const int n = Split (value, tokens, 3);
		for (int i = 0; i < 3; ++i) np.scrub_values[i] = i < n ? strtof (tokens[i], NULL) : 0;
		free (np.scrub_before);
		np.scrub_before = EditorNodeUI_BeginStep ();
		np.scrub = index;
		np.scrub_x = event->x;
		np.scrub_moved = false;
		return true;
	}
	if (event->type == UI_EVENT_MOUSE_MOVE && np.scrub == index)
	{
		const float dx = event->x - np.scrub_x;
		if (!np.scrub_moved && fabsf (dx) < 2) return true;
		np.scrub_moved = true;
		float value = np.scrub_values[f->part] + dx * f->speed;
		if (f->speed >= 1) value = roundf (value);
		else value = roundf (value / f->speed) * f->speed;
		char part[48], whole[256], error[160];
		snprintf (part, sizeof (part), "%.6g", value);
		Composed (f, part, whole, sizeof (whole));
		/* Within the drag the document changes by itself; the step is the
		 * whole drag, made when it ends. A value the field refuses (a limit
		 * past the other) is skipped. */
		if (EditorNodeFields_Set (Doc (), f->node, f->key, whole, error, sizeof (error), NULL, 0))
		{
			EditorNodeUI_MarkDirty ();
			if (f->edit) UI_SetText (f->edit, part);
		}
		return true;
	}
	if (event->type == UI_EVENT_MOUSE_UP && event->button == 1 && np.scrub == index)
	{
		char *before = np.scrub_before;
		np.scrub_before = NULL;
		np.scrub = -1;
		if (EditorNodeUI_EndStep (before))
		{
			char message[160];
			snprintf (message, sizeof (message), "%.90s set", f->key);
			Status (message);
		}
		return true;
	}
	return false;
}
static void HandleDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control;
	const np_field_t *f = &np.fields[(intptr_t)user];
	if (f->kind == NP_VECTOR && f->parts == 3)
	{
		/* An axis tag: its letter on a strip of the axis's colour. */
		static const char *const letters[] = {"X", "Y", "Z"};
		Fill ((ui_rect_t){rect.x, rect.y + 2, 2, rect.height - 4}, clip, np_axis[f->part]);
		TextMiddle (rect.x + 4, rect, letters[f->part], clip, np.scrub == (intptr_t)user ? np_text : np_dim);
		return;
	}
	if (f->kind == NP_VECTOR) /* two numbers: a range */
	{
		TextMiddle (rect.x + 1, rect, f->part ? "Max" : "Min", clip, np_dim);
		return;
	}
}
static void LabelDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control;
	const char *label = UI_GetText (control);
	const intptr_t scrub = (intptr_t)user;
	TextMiddle (rect.x + 2, rect, label, clip, scrub >= 0 && np.scrub == scrub ? np_accent_light : np_text);
}

/* ---- dropdowns and checkboxes ---- */

static int dropdown_field = -1;
static void DropdownChosen (int index, const char *text)
{
	(void)index;
	if (dropdown_field < 0 || dropdown_field >= np.field_count) return;
	np_field_t *f = &np.fields[dropdown_field];
	Commit (f, text);
}
static void DropdownAction (ui_control_t *control, void *user)
{
	const int index = (int)(intptr_t)user;
	np_field_t *f = &np.fields[index];
	dropdown_field = index;
	MenuBegin ();
	char current[160];
	FieldText (f, current, sizeof (current));
	if (!strcmp (f->key, "parent"))
	{
		MenuItem ("none", DropdownChosen, 0, "none", true);
		const editor_document_t *doc = Doc ();
		for (size_t i = 0; i < doc->num_nodes; ++i)
		{
			const editor_node_t *n = &doc->nodes[i];
			if (n->id == f->node) continue;
			char label[EDITOR_NODE_PANELS_PATH], value[24];
			snprintf (value, sizeof (value), "%u", (unsigned)n->id);
			snprintf (label, sizeof (label), "%s", n->name && *n->name ? n->name : value);
			MenuItem (label, DropdownChosen, (int)n->id, value, true);
		}
	}
	else if (!strcmp (f->key, "geometry.ref"))
	{
		static char refs[EDITOR_NODE_PANELS_MODELS][EDITOR_NODE_PANELS_PATH];
		size_t n = np.host.brush_refs ? np.host.brush_refs (np.host.user, refs, EDITOR_NODE_PANELS_MODELS) : 0;
		if (!n)
		{
			snprintf (refs[0], sizeof (refs[0]), "worldspawn");
			n = 1;
		}
		for (size_t i = 0; i < n; ++i)
			MenuItem (refs[i], DropdownChosen, (int)i, refs[i], true);
	}
	else if (!strcmp (f->key, "joint.stop_player"))
	{
		static const char *const labels[] = {"Off", "When At Limits", "Always"};
		for (int i = 0; f->options && f->options[i]; ++i)
			MenuItem (i < 3 ? labels[i] : f->options[i], DropdownChosen, i, f->options[i], true);
	}
	else
		for (int i = 0; f->options && f->options[i]; ++i) MenuItem (f->options[i], DropdownChosen, i, f->options[i], true);
	for (int i = 0; i < np.choice_count; ++i)
		if (np.menu_items[i] && (!strcmp (UI_GetText (np.menu_items[i]), current) || !strcmp (np.choices[i].text, current)))
			UI_SetChecked (np.menu_items[i], true);
	const ui_rect_t r = UI_GetRect (control);
	MenuOpen (r.x, r.y + r.height);
}
static void DropdownDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control;
	const np_field_t *f = &np.fields[(intptr_t)user];
	char shown[160];
	FieldText (f, shown, sizeof (shown));
	if (!strcmp (f->key, "parent") && !strcmp (shown, "none")) snprintf (shown, sizeof (shown), "None");
	else if (!strcmp (f->key, "joint.stop_player"))
	{
		if (!strcmp (shown, "limits")) snprintf (shown, sizeof (shown), "When At Limits");
		else if (!strcmp (shown, "always")) snprintf (shown, sizeof (shown), "Always");
		else if (!strcmp (shown, "off")) snprintf (shown, sizeof (shown), "Off");
	}
	Fill (rect, clip, np_button);
	Outline (rect, clip, np_border);
	TextMiddle (rect.x + 6, rect, shown, clip, np_text);
	Arrow (rect.x + rect.width - 13, rect.y + floorf (rect.height * 0.5f) - 2, 7, true, clip, np_dim);
}
static void CheckAction (ui_control_t *control, void *user)
{
	np_field_t *f = &np.fields[(intptr_t)user];
	const bool on = UI_IsChecked (control);
	if (!Commit (f, on ? "1" : "0")) UI_SetChecked (control, !on);
}
static void CheckDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)user;
	const float size = 14;
	const ui_rect_t box = {rect.x, rect.y + floorf ((rect.height - size) * 0.5f), size, size};
	Fill (box, clip, UI_IsChecked (control) ? np_accent : (ui_color_t){0.15f, 0.15f, 0.16f, 1});
	Outline (box, clip, np_border);
	if (UI_IsChecked (control))
	{
		/* a tick */
		for (int i = 0; i < 3; ++i) Fill ((ui_rect_t){box.x + 3 + i, box.y + 6 + i, 2, 2}, clip, np_text);
		for (int i = 0; i < 5; ++i) Fill ((ui_rect_t){box.x + 6 + i, box.y + 8 - i, 2, 2}, clip, np_text);
	}
}

/* ---- building the inspector ---- */

static np_field_t *NewField (np_kind_t kind, const char *key, int part, int parts, float speed, editor_node_id_t node)
{
	if (np.field_count >= NP_FIELDS) return NULL;
	np_field_t *f = &np.fields[np.field_count++];
	memset (f, 0, sizeof (*f));
	f->kind = kind;
	snprintf (f->key, sizeof (f->key), "%s", key);
	f->part = part;
	f->parts = parts;
	f->speed = speed;
	f->node = node;
	return f;
}
static ui_control_t *Row (ui_control_t *body, const char *label, int scrub_field)
{
	ui_control_t *row = UI_Add (body, UI_HBOX, "");
	if (!row) return NULL;
	UI_SetPadding (row, 0);
	UI_SetSpacing (row, 4);
	UI_SetMinSize (row, 0, NP_ROW_HEIGHT);
	ui_control_t *name = UI_Add (row, UI_CUSTOM, label);
	if (name)
	{
		UI_SetMinSize (name, NP_LABEL_WIDTH, NP_ROW_HEIGHT);
		UI_SetDraw (name, LabelDraw, (void *)(intptr_t)scrub_field);
		UI_SetMouseFilter (name, scrub_field >= 0 ? UI_MOUSE_STOP : UI_MOUSE_IGNORE);
		if (scrub_field >= 0)
		{
			UI_SetEvent (name, ScrubEvent, (void *)(intptr_t)scrub_field);
			np.fields[scrub_field].handle = name;
		}
	}
	return row;
}
static ui_control_t *Edit (ui_control_t *row, np_field_t *f)
{
	ui_control_t *edit = UI_Add (row, UI_LINE_EDIT, "");
	if (!edit) return NULL;
	const intptr_t index = f - np.fields;
	f->edit = edit;
	UI_SetExpand (edit, true, false);
	UI_SetMinSize (edit, 24, NP_ROW_HEIGHT);
	UI_SetAction (edit, EditAction, (void *)index);
	UI_SetEvent (edit, EditEvent, (void *)index);
	char shown[160];
	FieldText (f, shown, sizeof (shown));
	UI_SetText (edit, shown);
	return edit;
}
static void TextRow (ui_control_t *body, editor_node_id_t node, const char *key, const char *label)
{
	np_field_t *f = NewField (NP_TEXT, key, 0, 1, 0, node);
	ui_control_t *row = f ? Row (body, label, -1) : NULL;
	if (row) Edit (row, f);
}
static void NumberRow (ui_control_t *body, editor_node_id_t node, const char *key, const char *label, float speed)
{
	np_field_t *f = NewField (NP_NUMBER, key, 0, 1, speed, node);
	ui_control_t *row = f ? Row (body, label, (int)(f - np.fields)) : NULL;
	if (row) Edit (row, f);
}
static void VectorRow (ui_control_t *body, editor_node_id_t node, const char *key, const char *label, int parts, float speed)
{
	ui_control_t *row = Row (body, label, -1);
	if (!row) return;
	UI_SetSpacing (row, 3);
	for (int i = 0; i < parts; ++i)
	{
		np_field_t *f = NewField (NP_VECTOR, key, i, parts, speed, node);
		if (!f) return;
		ui_control_t *tag = UI_Add (row, UI_CUSTOM, "");
		if (!tag) return;
		UI_SetMinSize (tag, parts == 3 ? 13 : 26, NP_ROW_HEIGHT);
		UI_SetDraw (tag, HandleDraw, (void *)(intptr_t)(f - np.fields));
		UI_SetEvent (tag, ScrubEvent, (void *)(intptr_t)(f - np.fields));
		UI_SetMouseFilter (tag, UI_MOUSE_STOP);
		f->handle = tag;
		Edit (row, f);
	}
}
static void DropdownRow (ui_control_t *body, editor_node_id_t node, const char *key, const char *label, const char *const *options)
{
	np_field_t *f = NewField (NP_DROPDOWN, key, 0, 1, 0, node);
	ui_control_t *row = f ? Row (body, label, -1) : NULL;
	ui_control_t *button = row ? UI_Add (row, UI_BUTTON, "") : NULL;
	if (!button) return;
	f->options = options;
	f->button = button;
	UI_SetExpand (button, true, false);
	UI_SetMinSize (button, 24, NP_ROW_HEIGHT);
	UI_SetFocusable (button, false);
	UI_SetDraw (button, DropdownDraw, (void *)(intptr_t)(f - np.fields));
	UI_SetAction (button, DropdownAction, (void *)(intptr_t)(f - np.fields));
}
static void CheckRow (ui_control_t *body, editor_node_id_t node, const char *key, const char *label)
{
	np_field_t *f = NewField (NP_CHECK, key, 0, 1, 0, node);
	ui_control_t *row = f ? Row (body, label, -1) : NULL;
	ui_control_t *box = row ? UI_Add (row, UI_CHECKBOX, "") : NULL;
	if (!box) return;
	f->button = box;
	UI_SetMinSize (box, 18, NP_ROW_HEIGHT);
	UI_SetFocusable (box, false);
	UI_SetDraw (box, CheckDraw, (void *)(intptr_t)(f - np.fields));
	UI_SetAction (box, CheckAction, (void *)(intptr_t)(f - np.fields));
	char value[16];
	FieldText (f, value, sizeof (value));
	UI_SetChecked (box, !strcmp (value, "1"));
}

static void HeaderDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	const int type = (int)(intptr_t)user;
	const bool shut = type >= 0 && type < NP_FOLD && np.folded[type];
	Fill (rect, clip, UI_GetHover (UI_GetContext (control)) == control ? np_header_hover : np_header_bg);
	Fill ((ui_rect_t){rect.x, rect.y, rect.width, 1}, clip, (ui_color_t){0.33f, 0.33f, 0.35f, 1});
	Fill ((ui_rect_t){rect.x, rect.y + rect.height - 1, rect.width, 1}, clip, np_border);
	Arrow (rect.x + 7, rect.y + floorf (rect.height * 0.5f) - (shut ? 4 : 2), 8, !shut, clip, np_dim);
	/* A small square, the card's mark, then its title. */
	const ui_color_t script_mark = {0.62f, 0.45f, 0.85f, 1};
	const ui_color_t mark = type >= EDITOR_COMP_COUNT ? script_mark : type == EDITOR_COMP_NONE ? np_accent_light : type == EDITOR_COMP_TRANSFORM ? np_axis[2] :
		type == EDITOR_COMP_PHYSICS_JOINT ? (ui_color_t){0.85f, 0.62f, 0.25f, 1} : type == EDITOR_COMP_INTERACTABLE ? np_axis[1] : np_dim;
	Fill ((ui_rect_t){rect.x + 20, rect.y + floorf (rect.height * 0.5f) - 4, 8, 8}, clip, mark);
	TextMiddle (rect.x + 34, rect, UI_GetText (control), clip, np_text);
}
static bool HeaderEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control;
	const int type = (int)(intptr_t)user;
	if (event->type == UI_EVENT_MOUSE_DOWN && event->button == 1)
	{
		if (type >= 0 && type < NP_FOLD) np.folded[type] = !np.folded[type];
		return true;
	}
	return event->type == UI_EVENT_MOUSE_UP;
}
static void RemoveAction (ui_control_t *control, void *user)
{
	(void)control;
	const np_button_t *b = &np.buttons[(intptr_t)user];
	const editor_node_id_t id = EditorNodeInspector_Selected ();
	char message[96];
	if (b->value < 0)
	{
		const char *title = b->name + 7; /* "remove:" */
		if (EditorNodeUI_RemoveScript (id, title))
		{
			snprintf (message, sizeof (message), "Removed %s", title);
			Status (message);
		}
		return;
	}
	if (EditorNodeUI_RemoveComponent (id, (editor_component_type_t)b->value))
	{
		snprintf (message, sizeof (message), "Removed %s", b->name + 7);
		Status (message);
	}
}
static void DeleteAction (ui_control_t *control, void *user)
{
	(void)control;
	(void)user;
	const editor_node_id_t id = EditorNodeInspector_Selected ();
	if (EditorNodeUI_DeleteNode (id)) Status ("Node deleted");
}
static void BodyDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control;
	(void)user;
	Fill (rect, clip, np_body_bg);
}
/* A card: its header, and the body its rows go in (NULL while folded). */
static ui_control_t *Card (const char *title, int type, bool removable)
{
	ui_control_t *card = UI_Add (np.content, UI_VBOX, "");
	ui_control_t *header = card ? UI_Add (card, UI_CUSTOM, title) : NULL;
	if (!header) return NULL;
	UI_SetPadding (card, 0);
	UI_SetSpacing (card, 0);
	UI_SetMinSize (header, 0, NP_HEADER_HEIGHT);
	UI_SetPadding (header, 0);
	UI_SetDraw (header, HeaderDraw, (void *)(intptr_t)type);
	UI_SetEvent (header, HeaderEvent, (void *)(intptr_t)type);
	UI_SetMouseFilter (header, UI_MOUSE_STOP);
	if (np.card_count < NP_CARDS)
	{
		snprintf (np.card_title_text[np.card_count], sizeof (np.card_title_text[0]), "%s", title);
		np.card_titles[np.card_count] = np.card_title_text[np.card_count];
		np.card_headers[np.card_count] = header;
		++np.card_count;
	}
	if (removable)
	{
		char name[48];
		snprintf (name, sizeof (name), "remove:%s", title);
		np_button_t *b = AddButton (header, name, "x", RemoveAction, type >= EDITOR_COMP_COUNT ? -1 : type);
		if (b) UI_SetRect (b->control, (ui_edges_t){1, 0, 1, 0}, (ui_edges_t){-22, 3, -4, NP_HEADER_HEIGHT - 3});
		if (b) UI_SetTooltip (b->control, "Remove Component");
	}
	if (type < 0 || type >= NP_FOLD || np.folded[type]) return NULL;
	ui_control_t *body = UI_Add (card, UI_VBOX, "");
	if (!body) return NULL;
	UI_SetPadding (body, 6);
	UI_SetSpacing (body, 3);
	UI_SetDraw (body, BodyDraw, NULL);
	return body;
}

static const char *const joint_types[] = {"revolute", "prismatic", "fixed", NULL};
static const char *const stop_modes[] = {"off", "limits", "always", NULL};
static const char *const interaction_kinds[] = {"grab", "use", "toggle", NULL};

static void ModelPicked (int index, const char *text)
{
	(void)index;
	char error[160] = "", note[96] = "";
	const bool ok = EditorNodeUI_SetField (EditorNodeInspector_Selected (), "model.path", text, error, sizeof (error), note, sizeof (note));
	Said (ok, "model.path", error, note);
}
static void PickModelAction (ui_control_t *control, void *user)
{
	(void)user;
	static char paths[EDITOR_NODE_PANELS_MODELS][EDITOR_NODE_PANELS_PATH];
	const size_t count = np.host.models ? np.host.models (np.host.user, paths, EDITOR_NODE_PANELS_MODELS) : 0;
	MenuBegin ();
	MenuItem ("(none)", ModelPicked, 0, "", true);
	for (size_t i = 0; i < count; ++i) MenuItem (paths[i], ModelPicked, (int)i, paths[i], true);
	if (!count) MenuItem ("No models found", NULL, 0, NULL, false);
	const ui_rect_t r = UI_GetRect (control);
	MenuOpen (r.x, r.y + r.height);
}

static void AddChosen (int index, const char *text)
{
	(void)index;
	EditorNodePanels_AddComponent (text);
}
static bool Has (const editor_node_t *node, editor_component_type_t type) { return node && EditorNode_GetComponent (node, type) != NULL; }
static void AddComponentAction (ui_control_t *control, void *user)
{
	(void)user;
	const editor_node_t *node = Selected ();
	if (!node) return;
	const editor_comp_physics_joint_t *joint = EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT);
	const bool inter = Has (node, EDITOR_COMP_INTERACTABLE);
	MenuBegin ();
	MenuItem ("Transform", AddChosen, 0, NULL, !Has (node, EDITOR_COMP_TRANSFORM));
	MenuItem ("Model", AddChosen, 0, NULL, !Has (node, EDITOR_COMP_MODEL));
	MenuItem ("Geometry", AddChosen, 0, NULL, !Has (node, EDITOR_COMP_GEOMETRY));
	MenuItem ("Interactable", AddChosen, 0, NULL, !inter);
	MenuItem ("Physics Joint", AddChosen, 0, NULL, !joint);
	MenuSeparator ();
	MenuItem ("Hinge", AddChosen, 0, NULL, !(joint && inter && joint->type == EDITOR_JOINT_REVOLUTE));
	MenuItem ("Slider", AddChosen, 0, NULL, !(joint && inter && joint->type == EDITOR_JOINT_PRISMATIC));
	MenuItem ("Fixed Joint", AddChosen, 0, NULL, !(joint && inter && joint->type == EDITOR_JOINT_FIXED));
	const editor_script_registry_t *reg = EditorScript_Registry ();
	if (reg->count || reg->error[0])
	{
		MenuSeparator ();
		if (reg->error[0] && !reg->count)
		{
			char line[192];
			snprintf (line, sizeof (line), "%s", reg->error);
			MenuItem (line, NULL, 0, NULL, false);
		}
		for (int i = 0; i < reg->count; ++i)
			MenuItem (reg->items[i].name, AddChosen, 0, NULL, !EditorNode_FindScript (node, reg->items[i].name));
	}
	const ui_rect_t r = UI_GetRect (control);
	MenuOpen (r.x, r.y + r.height);
}

static char template_name[64];
static void SaveTemplateAction (ui_control_t *control, void *user);

static void SpacerRow (ui_control_t *parent, float height)
{
	ui_control_t *gap = UI_Add (parent, UI_CUSTOM, "");
	if (gap) { UI_SetMinSize (gap, 0, height); UI_SetMouseFilter (gap, UI_MOUSE_IGNORE); }
}
static void HintDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)user;
	TextMiddle (rect.x + 8, rect, UI_GetText (control), clip, np_dim);
}
static void Hint (ui_control_t *parent, const char *text)
{
	ui_control_t *hint = UI_Add (parent, UI_CUSTOM, text);
	if (!hint) return;
	UI_SetMinSize (hint, 0, NP_ROW_HEIGHT);
	UI_SetDraw (hint, HintDraw, NULL);
	UI_SetMouseFilter (hint, UI_MOUSE_IGNORE);
}

static int ScriptFold (const char *name)
{
	for (int i = 0; i < np.script_fold_count; ++i)
		if (!strcmp (np.script_fold_name[i], name)) return EDITOR_COMP_COUNT + i;
	if (np.script_fold_count >= EDITOR_SCRIPT_MAX) return EDITOR_COMP_COUNT;
	snprintf (np.script_fold_name[np.script_fold_count], EDITOR_SCRIPT_NAME, "%s", name);
	np.folded[EDITOR_COMP_COUNT + np.script_fold_count] = false;
	return EDITOR_COMP_COUNT + np.script_fold_count++;
}

static void ScriptRows (ui_control_t *body, editor_node_id_t id, const editor_script_instance_t *inst)
{
	const editor_script_component_t *schema = EditorScript_Find (inst->name);
	if (schema && schema->persist) Hint (body, "Kept between levels");
	const int nfields = schema ? schema->nfields : (int)inst->num_fields;
	for (int f = 0; f < nfields; ++f)
	{
		const char *fname = schema ? schema->fields[f].name : inst->fields[f].name;
		const char	kind = schema ? schema->fields[f].kind : inst->fields[f].kind;
		char		key[96];
		snprintf (key, sizeof (key), "qs.%s.%s", inst->name, fname);
		switch (kind)
		{
		case 'b': CheckRow (body, id, key, fname); break;
		case 'v': VectorRow (body, id, key, fname, 3, 0.05f); break;
		case 'f': NumberRow (body, id, key, fname, 0.1f); break;
		default: TextRow (body, id, key, fname); break;
		}
	}
}

static void BuildInspector (void)
{
	if (np.content) UI_Remove (np.content);
	np.field_count = 0;
	np.card_count = 0;
	/* Buttons of the Hierarchy stay; the inspector's are made again. */
	int keep = 0;
	for (int i = 0; i < np.button_count; ++i)
		if (!strcmp (np.buttons[i].name, "create")) keep = i + 1;
	np.button_count = keep;
	np.content = UI_Add (np.insp_scroll, UI_VBOX, "");
	if (!np.content) return;
	UI_SetRect (np.content, (ui_edges_t){0, 0, 1, 0}, (ui_edges_t){0, 0, 0, 0});
	UI_SetPadding (np.content, 0);
	UI_SetSpacing (np.content, 1);
	const editor_node_t *node = Selected ();
	if (!node)
	{
		SpacerRow (np.content, 6);
		Hint (np.content, "No node selected.");
		Hint (np.content, "Pick one in the Hierarchy, or press +");
		Hint (np.content, "there to create one.");
		return;
	}
	const editor_node_id_t id = node->id;
	ui_control_t	   *body = Card ("Node", EDITOR_COMP_NONE, false);
	if (body)
	{
		TextRow (body, id, "name", "Name");
		DropdownRow (body, id, "parent", "Parent", NULL);
		ui_control_t *row = Row (body, "", -1);
		if (row)
		{
			char label[32];
			snprintf (label, sizeof (label), "id %u", (unsigned)id);
			ui_control_t *ident = UI_Add (row, UI_CUSTOM, label);
			if (ident) { UI_SetExpand (ident, true, false); UI_SetDraw (ident, HintDraw, NULL); UI_SetMouseFilter (ident, UI_MOUSE_IGNORE); }
			np_button_t *save = np.host.save_template ? AddButton (row, "save_template", "Save as Template", SaveTemplateAction, 0) : NULL;
			if (save) UI_SetMinSize (save->control, 112, NP_ROW_HEIGHT);
			np_button_t *del = AddButton (row, "delete", "Delete", DeleteAction, 0);
			if (del) { del->danger = true; UI_SetMinSize (del->control, 56, NP_ROW_HEIGHT); }
		}
	}
	if (Has (node, EDITOR_COMP_TRANSFORM) && (body = Card ("Transform", EDITOR_COMP_TRANSFORM, true)))
	{
		VectorRow (body, id, "transform.origin", "Position", 3, 1);
		VectorRow (body, id, "transform.angles", "Rotation", 3, 1);
	}
	if (Has (node, EDITOR_COMP_MODEL) && (body = Card ("Model", EDITOR_COMP_MODEL, true)))
	{
		np_field_t   *f = NewField (NP_TEXT, "model.path", 0, 1, 0, id);
		ui_control_t *row = f ? Row (body, "Model", -1) : NULL;
		if (row)
		{
			Edit (row, f);
			np_button_t *pick = AddButton (row, "pick_model", "...", PickModelAction, 0);
			if (pick) { UI_SetMinSize (pick->control, 26, NP_ROW_HEIGHT); UI_SetTooltip (pick->control, "Pick a model"); }
		}
		VectorRow (body, id, "model.mins", "Bounds Min", 3, 1);
		VectorRow (body, id, "model.maxs", "Bounds Max", 3, 1);
	}
	if (Has (node, EDITOR_COMP_GEOMETRY) && (body = Card ("Geometry", EDITOR_COMP_GEOMETRY, true))) DropdownRow (body, id, "geometry.ref", "Brush Ref", NULL);
	if (Has (node, EDITOR_COMP_INTERACTABLE) && (body = Card ("Interactable", EDITOR_COMP_INTERACTABLE, true)))
	{
		DropdownRow (body, id, "interactable.kind", "Kind", interaction_kinds);
		TextRow (body, id, "interactable.prompt", "Prompt");
		NumberRow (body, id, "interactable.strength", "Strength", 0.05f);
	}
	const editor_comp_physics_joint_t *joint = EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT);
	if (joint)
	{
		const char *title = joint->type == EDITOR_JOINT_PRISMATIC ? "Slider Joint" : joint->type == EDITOR_JOINT_FIXED ? "Fixed Joint" : "Hinge Joint";
		if ((body = Card (title, EDITOR_COMP_PHYSICS_JOINT, true)))
		{
			DropdownRow (body, id, "joint.type", "Type", joint_types);
			if (joint->type != EDITOR_JOINT_FIXED) VectorRow (body, id, "joint.axis", "Axis", 3, 0.05f);
			VectorRow (body, id, "joint.anchor", "Anchor", 3, 1);
			if (joint->type != EDITOR_JOINT_FIXED)
			{
				CheckRow (body, id, "joint.enable_limit", "Use Limits");
				VectorRow (body, id, "joint.limits", joint->type == EDITOR_JOINT_PRISMATIC ? "Limits (u)" : "Limits (deg)", 2, 1);
			}
			NumberRow (body, id, "joint.mass", "Mass (kg)", 0.5f);
			NumberRow (body, id, "joint.damping", "Damping", 0.05f);
			/* A weld is a wall. Stop Player would not change that. */
			if (joint->type != EDITOR_JOINT_FIXED) DropdownRow (body, id, "joint.stop_player", "Stop Player", stop_modes);
		}
	}
	for (size_t s = 0; s < node->num_scripts; ++s)
	{
		const editor_script_instance_t *inst = &node->scripts[s];
		if ((body = Card (inst->name, ScriptFold (inst->name), true))) ScriptRows (body, id, inst);
	}
	SpacerRow (np.content, 8);
	ui_control_t *row = UI_Add (np.content, UI_HBOX, "");
	if (row)
	{
		UI_SetPadding (row, 0);
		ui_control_t *left = UI_Add (row, UI_CUSTOM, ""), *right;
		np_button_t	 *add = AddButton (row, "add_component", "Add Component", AddComponentAction, 0);
		right = UI_Add (row, UI_CUSTOM, "");
		if (left && right && add)
		{
			UI_SetExpand (left, true, false);
			UI_SetExpand (right, true, false);
			UI_SetMouseFilter (left, UI_MOUSE_IGNORE);
			UI_SetMouseFilter (right, UI_MOUSE_IGNORE);
			UI_SetMinSize (add->control, 168, 24);
		}
	}
	SpacerRow (np.content, 12);
}

/* What the inspector's shape depends on. */
static void CardSignature (char *out, size_t size)
{
	const editor_node_t *node = Selected ();
	size_t				 used = (size_t)snprintf (out, size, "%u|", node ? (unsigned)node->id : 0u);
	if (node)
		for (size_t i = 0; i < node->num_components && used < size; ++i)
		{
			const editor_component_t *c = &node->components[i];
			const int				  sub = c->type == EDITOR_COMP_PHYSICS_JOINT ? (int)((const editor_comp_physics_joint_t *)c->data)->type : 0;
			used += (size_t)snprintf (out + used, size - used, "%d.%d,", (int)c->type, sub);
		}
	if (node)
		for (size_t s = 0; s < node->num_scripts && used < size; ++s)
			used += (size_t)snprintf (out + used, size - used, "S%s,", node->scripts[s].name);
	if (used < size) used += (size_t)snprintf (out + used, size - used, "g%u", EditorScript_Generation ());
	for (int i = 0; i < NP_FOLD && used < size; ++i) used += (size_t)snprintf (out + used, size - used, "%d", np.folded[i] ? 1 : 0);
}

/* ---- the Hierarchy ---- */

static void RowDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control;
	const int index = (int)(intptr_t)user;
	if (index < 0 || index >= np.row_count) return;
	const editor_node_id_t id = np.rows[index].id;
	const bool			   selected = EditorNodeInspector_Selected () == id;
	if (selected) Fill (rect, clip, np_accent);
	else if (np.dragging && np.drop_node == id) Outline (rect, clip, np_accent_light);
	else if (UI_GetHover (UI_GetContext (control)) == control) Fill (rect, clip, np_row_hover);
	const editor_node_t *node = EditorNode_Get (Doc (), id);
	if (!node) return;
	const float x = rect.x + 6 + np.rows[index].depth * NP_INDENT;
	if (np.rows[index].parent_of_any) Arrow (x, rect.y + floorf (rect.height * 0.5f) - 2, 7, true, clip, selected ? np_text : np_dim);
	/* a small cube mark: grabbable nodes in the accent */
	const bool grabbable = Has (node, EDITOR_COMP_INTERACTABLE) && Has (node, EDITOR_COMP_PHYSICS_JOINT);
	const ui_rect_t mark = {x + 11, rect.y + floorf (rect.height * 0.5f) - 4, 8, 8};
	Fill (mark, clip, grabbable ? (ui_color_t){0.85f, 0.62f, 0.25f, 1} : Has (node, EDITOR_COMP_TRANSFORM) ? np_axis[2] : np_dim);
	char name[80];
	if (node->name && *node->name) snprintf (name, sizeof (name), "%s", node->name);
	else snprintf (name, sizeof (name), "node %u", (unsigned)id);
	TextMiddle (x + 24, rect, name, clip, np_text);
}
static int RowAt (float x, float y)
{
	for (int i = 0; i < np.row_count; ++i)
		if (Contains (UI_GetRect (np.rows[i].row), x, y)) return i;
	return -1;
}
static void Choose (editor_node_id_t id)
{
	EditorNodeInspector_Select (id);
	if (np.host.selected) np.host.selected (np.host.user, id);
}
static void ContextMenu (float x, float y);
static void Reparent (editor_node_id_t id, editor_node_id_t parent)
{
	char value[24], error[160] = "", note[96] = "";
	snprintf (value, sizeof (value), parent == EDITOR_NODE_NONE ? "none" : "%u", (unsigned)parent);
	const editor_node_t *node = EditorNode_Get (Doc (), id);
	if (!node || node->parent == parent) return;
	if (EditorNodeUI_SetField (id, "parent", value, error, sizeof (error), note, sizeof (note)))
		Status (parent == EDITOR_NODE_NONE ? "Node moved to the top" : "Node reparented");
	else Status (error);
}
static bool RowEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control;
	const int index = (int)(intptr_t)user;
	if (index < 0 || index >= np.row_count) return false;
	const editor_node_id_t id = np.rows[index].id;
	if (event->type == UI_EVENT_MOUSE_DOWN && event->button == 1)
	{
		Choose (id);
		np.press_node = id;
		np.press_x = event->x;
		np.press_y = event->y;
		np.dragging = false;
		return true;
	}
	if (event->type == UI_EVENT_MOUSE_DOWN && event->button == 2)
	{
		Choose (id);
		np.context_node = id;
		ContextMenu (event->x, event->y);
		return true;
	}
	if (event->type == UI_EVENT_MOUSE_MOVE && np.press_node == id)
	{
		if (!np.dragging && fabsf (event->x - np.press_x) + fabsf (event->y - np.press_y) > 4) np.dragging = true;
		if (np.dragging)
		{
			const int at = RowAt (event->x, event->y);
			np.drop_node = at >= 0 ? np.rows[at].id : EDITOR_NODE_NONE;
			np.drop_top = at < 0;
		}
		return true;
	}
	if (event->type == UI_EVENT_MOUSE_UP && event->button == 1 && np.press_node == id)
	{
		if (np.dragging)
		{
			/* Onto another row: under it. Onto the empty part: to the top. */
			const int at = RowAt (event->x, event->y);
			if (at >= 0 && np.rows[at].id != id) Reparent (id, np.rows[at].id);
			else if (at < 0 && Contains (UI_GetRect (np.tree_scroll), event->x, event->y)) Reparent (id, EDITOR_NODE_NONE);
		}
		np.press_node = EDITOR_NODE_NONE;
		np.dragging = false;
		np.drop_node = EDITOR_NODE_NONE;
		return true;
	}
	return false;
}
static bool BackEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control;
	(void)user;
	if (event->type == UI_EVENT_MOUSE_DOWN && event->button == 1)
	{
		Choose (EDITOR_NODE_NONE);
		return true;
	}
	if (event->type == UI_EVENT_MOUSE_DOWN && event->button == 2)
	{
		np.context_node = EDITOR_NODE_NONE;
		ContextMenu (event->x, event->y);
		return true;
	}
	return event->type == UI_EVENT_MOUSE_UP;
}
static void AddRows (const editor_document_t *doc, editor_node_id_t parent, int depth)
{
	if (depth > 32) return;
	for (size_t i = 0; i < doc->num_nodes && np.row_count < NP_ROWS; ++i)
	{
		const editor_node_t *n = &doc->nodes[i];
		/* a node whose parent is not in the document is at the top */
		const editor_node_id_t up = n->parent && EditorNode_Get ((editor_document_t *)doc, n->parent) ? n->parent : EDITOR_NODE_NONE;
		if (up != parent || n->id == parent) continue;
		ui_control_t *row = UI_Add (np.tree, UI_CUSTOM, "");
		if (!row) return;
		const int index = np.row_count++;
		np.rows[index].row = row;
		np.rows[index].id = n->id;
		np.rows[index].depth = depth;
		np.rows[index].parent_of_any = false;
		for (size_t j = 0; j < doc->num_nodes; ++j)
			if (doc->nodes[j].parent == n->id && doc->nodes[j].id != n->id) np.rows[index].parent_of_any = true;
		UI_SetMinSize (row, 0, NP_TREE_ROW);
		UI_SetDraw (row, RowDraw, (void *)(intptr_t)index);
		UI_SetEvent (row, RowEvent, (void *)(intptr_t)index);
		UI_SetMouseFilter (row, UI_MOUSE_STOP);
		AddRows (doc, n->id, depth + 1);
	}
}
static void BuildTree (void)
{
	if (np.tree) UI_Remove (np.tree);
	np.row_count = 0;
	np.tree = UI_Add (np.tree_scroll, UI_VBOX, "");
	if (!np.tree) return;
	UI_SetRect (np.tree, (ui_edges_t){0, 0, 1, 0}, (ui_edges_t){0, 2, 0, 2});
	UI_SetPadding (np.tree, 0);
	UI_SetSpacing (np.tree, 0);
	UI_SetMouseFilter (np.tree, UI_MOUSE_PASS);
	AddRows (Doc (), EDITOR_NODE_NONE, 0);
}
static void TreeSignature (char *out, size_t size)
{
	const editor_document_t *doc = Doc ();
	size_t					 used = 0;
	out[0] = 0;
	for (size_t i = 0; i < doc->num_nodes && used + 1 < size; ++i)
		used += (size_t)snprintf (out + used, size - used, "%u/%u/%s;", (unsigned)doc->nodes[i].id, (unsigned)doc->nodes[i].parent,
			doc->nodes[i].name ? doc->nodes[i].name : "");
}

/* ---- creating ---- */

editor_node_id_t EditorNodePanels_CreateNode (bool in_view, editor_node_id_t parent)
{
	editor_document_t *doc = Doc ();
	char			   name[32];
	EditorNodeUI_UniqueName (name, sizeof (name));
	float origin[3] = {0, 0, 0};
	/* a child starts where its parent is (origins are in the world), else in view */
	const editor_node_t			  *parent_node = parent != EDITOR_NODE_NONE ? EditorNode_Get (doc, parent) : NULL;
	const editor_comp_transform_t *parent_xf = parent_node ? EditorNode_GetComponent (parent_node, EDITOR_COMP_TRANSFORM) : NULL;
	if (in_view && parent_xf) memcpy (origin, parent_xf->origin, sizeof (origin));
	else if (in_view && np.host.place && !np.host.place (np.host.user, origin)) origin[0] = origin[1] = origin[2] = 0;
	char				  *before = EditorNodeUI_BeginStep ();
	const editor_node_id_t id = in_view ? EditorNode_CreatePoint (doc, name, origin, parent) : EditorNode_Create (doc, name, parent);
	EditorNodeUI_EndStep (before);
	if (id == EDITOR_NODE_NONE) { Status ("Could not create a node"); return id; }
	Choose (id);
	char message[96];
	snprintf (message, sizeof (message), "Created %s", name);
	Status (message);
	return id;
}
static void CreateChosen (int index, const char *text)
{
	(void)text;
	const editor_node_id_t parent = index >= 2 ? np.context_node : EDITOR_NODE_NONE;
	EditorNodePanels_CreateNode (index != 1, parent);
}
static void TemplateChosen (int index, const char *text)
{
	(void)index;
	if (!np.host.place_template) return;
	float origin[3] = {0, 0, 0};
	if (np.host.place && !np.host.place (np.host.user, origin)) origin[0] = origin[1] = origin[2] = 0;
	const editor_node_id_t id = np.host.place_template (np.host.user, text, origin);
	if (id != EDITOR_NODE_NONE) Choose (id);
}
static void NodeChosen (int index, const char *text)
{
	(void)text;
	const editor_node_id_t id = np.context_node;
	if (index == 0) Reparent (id, EDITOR_NODE_NONE);
	else if (index == 1 && EditorNodeUI_DeleteNode (id)) Status ("Node deleted");
}
static void ContextMenu (float x, float y)
{
	static char names[EDITOR_NODE_PANELS_TEMPLATES][EDITOR_NODE_PANELS_PATH];
	const editor_node_t *node = np.context_node ? EditorNode_Get (Doc (), np.context_node) : NULL;
	MenuBegin ();
	MenuItem ("Create Node", CreateChosen, 0, NULL, true);
	MenuItem ("Create Empty", CreateChosen, 1, NULL, true);
	MenuItem ("Create Child Node", CreateChosen, 2, NULL, node != NULL);
	const size_t templates = np.host.templates ? np.host.templates (np.host.user, names, EDITOR_NODE_PANELS_TEMPLATES) : 0;
	if (templates)
	{
		MenuSeparator ();
		for (size_t i = 0; i < templates; ++i)
		{
			char label[96];
			snprintf (label, sizeof (label), "Template: %s", names[i]);
			MenuItem (label, TemplateChosen, (int)i, names[i], np.host.place_template != NULL);
		}
	}
	if (node)
	{
		MenuSeparator ();
		MenuItem ("Unparent", NodeChosen, 0, NULL, node->parent != EDITOR_NODE_NONE);
		MenuItem ("Delete", NodeChosen, 1, NULL, true);
	}
	MenuOpen (x, y);
}
static void CreateAction (ui_control_t *control, void *user)
{
	(void)user;
	np.context_node = EditorNodeInspector_Selected ();
	const ui_rect_t r = UI_GetRect (control);
	ContextMenu (r.x, r.y + r.height);
}
static void SaveTemplateAction (ui_control_t *control, void *user)
{
	(void)control;
	(void)user;
	const editor_node_t *node = Selected ();
	if (!node || !np.host.save_template) return;
	snprintf (template_name, sizeof (template_name), "%s", node->name && *node->name ? node->name : "template");
	np.host.save_template (np.host.user, node->id, template_name);
}

bool EditorNodePanels_AddComponent (const char *entry)
{
	editor_node_t *node = Selected ();
	if (!node) { Status ("Select a node first"); return false; }
	static const struct { const char *entry; editor_component_type_t type; int joint; } table[] = {
		{"Transform", EDITOR_COMP_TRANSFORM, -1}, {"Model", EDITOR_COMP_MODEL, -1}, {"Geometry", EDITOR_COMP_GEOMETRY, -1},
		{"Interactable", EDITOR_COMP_INTERACTABLE, -1}, {"Physics Joint", EDITOR_COMP_PHYSICS_JOINT, -1},
		{"Hinge", EDITOR_COMP_PHYSICS_JOINT, EDITOR_JOINT_REVOLUTE}, {"Slider", EDITOR_COMP_PHYSICS_JOINT, EDITOR_JOINT_PRISMATIC},
		{"Fixed Joint", EDITOR_COMP_PHYSICS_JOINT, EDITOR_JOINT_FIXED}};
	int which = -1;
	for (int i = 0; i < (int)(sizeof (table) / sizeof (table[0])); ++i)
		if (entry && !strcmp (entry, table[i].entry)) which = i;
	const editor_node_id_t id = node->id;
	if (which < 0)
	{
		const editor_script_component_t *schema = entry ? EditorScript_Find (entry) : NULL;
		if (!schema) { Status ("No such component"); return false; }
		if (EditorNode_FindScript (node, schema->name)) { Status ("The node has that component already"); return false; }
		char	  *before = EditorNodeUI_BeginStep ();
		node = EditorNode_Get (Doc (), id);
		const bool added = node && EditorScript_AddToNode (node, schema->name);
		const bool stepped = EditorNodeUI_EndStep (before);
		if (!added || !stepped) { Status ("Nothing to add"); return false; }
		char message[96];
		snprintf (message, sizeof (message), "%s added", schema->name);
		Status (message);
		return true;
	}
	char				  *before = EditorNodeUI_BeginStep ();
	node = EditorNode_Get (Doc (), id);
	bool		  added = false;
	unsigned char data[512];
	if (table[which].joint < 0)
	{
		if (Has (node, table[which].type))
		{
			free (before);
			Status ("The node has that component already");
			return false;
		}
		EditorNode_DefaultComponent (table[which].type, data, sizeof (data));
		if (table[which].type == EDITOR_COMP_TRANSFORM && np.host.place) np.host.place (np.host.user, ((editor_comp_transform_t *)data)->origin);
		if (table[which].type == EDITOR_COMP_MODEL)
		{
			/* a box to see and to pick until the bounds are set: 32 units, about the origin */
			editor_comp_model_t *model = (editor_comp_model_t *)data;
			for (int k = 0; k < 3; ++k) { model->mins[k] = -16; model->maxs[k] = 16; }
		}
		added = EditorNode_AddComponent (node, table[which].type, data, EditorNode_ComponentSize (table[which].type));
	}
	else
	{
		/* A preset: the generic grab path, Interactable + PhysicsJoint of the
		 * type, and a Transform for it to have a place. */
		if (!Has (node, EDITOR_COMP_TRANSFORM))
		{
			EditorNode_DefaultComponent (EDITOR_COMP_TRANSFORM, data, sizeof (data));
			if (np.host.place) np.host.place (np.host.user, ((editor_comp_transform_t *)data)->origin);
			added |= EditorNode_AddComponent (node, EDITOR_COMP_TRANSFORM, data, EditorNode_ComponentSize (EDITOR_COMP_TRANSFORM));
		}
		if (!Has (node, EDITOR_COMP_INTERACTABLE))
		{
			EditorNode_DefaultComponent (EDITOR_COMP_INTERACTABLE, data, sizeof (data));
			added |= EditorNode_AddComponent (node, EDITOR_COMP_INTERACTABLE, data, EditorNode_ComponentSize (EDITOR_COMP_INTERACTABLE));
		}
		editor_comp_physics_joint_t *joint = EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT);
		if (!joint)
		{
			editor_comp_physics_joint_t made;
			EditorNode_DefaultComponent (EDITOR_COMP_PHYSICS_JOINT, &made, sizeof (made));
			made.type = (editor_joint_type_t)table[which].joint;
			/* a slider's natural axis is along the floor; a hinge turns about up */
			if (made.type == EDITOR_JOINT_PRISMATIC) { made.axis[0] = 1; made.axis[1] = 0; made.axis[2] = 0; }
			added |= EditorNode_AddComponent (node, EDITOR_COMP_PHYSICS_JOINT, &made, sizeof (made));
		}
		else if ((int)joint->type != table[which].joint)
		{
			char error[160];
			added |= EditorNodeFields_Set (Doc (), id, "joint.type", joint_types[table[which].joint], error, sizeof (error), NULL, 0);
			if (!added) { free (before); Status (error); return false; }
		}
	}
	const bool stepped = EditorNodeUI_EndStep (before);
	char	   message[96];
	if (!added || !stepped) { Status ("Nothing to add: the node has it already"); return false; }
	snprintf (message, sizeof (message), table[which].joint < 0 ? "%s added" : "%s added (Interactable + PhysicsJoint)", entry);
	Status (message);
	return true;
}

/* ---- the panels ---- */

static void TabDraw (float x, const char *text, bool lit, ui_rect_t rect, ui_rect_t clip, float *out_x, float *out_w)
{
	const float w = TextWidth (text) + 20;
	if (lit)
	{
		Fill ((ui_rect_t){x, rect.y + 3, w, rect.height - 4}, clip, np_body_bg);
		Fill ((ui_rect_t){x, rect.y + 3, w, 2}, clip, np_accent_light);
	}
	TextMiddle (x + 10, (ui_rect_t){rect.x, rect.y + 3, rect.width, rect.height - 3}, text, clip, lit ? np_text : np_dim);
	*out_x = x;
	*out_w = w;
}
static void TitleDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)user;
	Fill (rect, clip, np_title_bg);
	Fill ((ui_rect_t){rect.x, rect.y + rect.height - 1, rect.width, 1}, clip, np_border);
	/* a tab: the panel's name over an accent line; the Inspector can have a second */
	const bool tabs = control == np.insp_title && np.host.other_tab;
	float x, w;
	TabDraw (rect.x + 4, UI_GetText (control), !tabs || np.tab == 0, rect, clip, &x, &w);
	if (tabs)
	{
		np.tab_x[0] = x;
		np.tab_w[0] = w;
		TabDraw (x + w + 2, np.host.other_tab, np.tab == 1, rect, clip, &np.tab_x[1], &np.tab_w[1]);
	}
}
static bool TitleEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control;
	(void)user;
	if (event->type != UI_EVENT_MOUSE_DOWN || event->button != 1 || !np.host.other_tab) return false;
	for (int i = 0; i < 2; ++i)
		if (event->x >= np.tab_x[i] && event->x < np.tab_x[i] + np.tab_w[i])
		{
			EditorNodePanels_SetTab (i);
			if (np.host.tab) np.host.tab (np.host.user, i);
			return true;
		}
	return false;
}
void EditorNodePanels_SetTab (int tab)
{
	np.tab = tab == 1 && np.host.other_tab ? 1 : 0;
	if (np.insp_scroll) UI_SetVisible (np.insp_scroll, np.tab == 0);
	if (np.tab == 1 && np.menu && UI_IsMenuOpen (np.menu)) UI_CloseMenu (np.menu);
}
int EditorNodePanels_Tab (void) { return np.tab; }
static ui_control_t *Title (ui_control_t *panel, const char *text)
{
	ui_control_t *title = UI_Add (panel, UI_CUSTOM, text);
	if (!title) return NULL;
	UI_SetRect (title, (ui_edges_t){0, 0, 1, 0}, (ui_edges_t){0, 0, 0, NP_TITLE_HEIGHT});
	UI_SetDraw (title, TitleDraw, NULL);
	UI_SetMouseFilter (title, UI_MOUSE_STOP);
	return title;
}
static void PanelDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control;
	(void)user;
	Fill (rect, clip, np_body_bg);
	Fill ((ui_rect_t){rect.x, rect.y, 1, rect.height}, clip, np_border);
	Fill ((ui_rect_t){rect.x + rect.width - 1, rect.y, 1, rect.height}, clip, np_border);
}

bool EditorNodePanels_Create (ui_control_t *hierarchy, ui_control_t *inspector, const editor_node_panels_host_t *host)
{
	EditorNodePanels_Destroy ();
	if (!hierarchy || !inspector || !host) return false;
	np.host = *host;
	np.hierarchy = hierarchy;
	np.inspector = inspector;
	UI_SetDraw (hierarchy, PanelDraw, NULL);
	UI_SetDraw (inspector, PanelDraw, NULL);
	UI_SetPadding (hierarchy, 0);
	UI_SetPadding (inspector, 0);
	ui_control_t *title = Title (hierarchy, "Hierarchy");
	if (!title) return false;
	np_button_t *create = AddButton (title, "create", "+", CreateAction, 0);
	if (!create) return false;
	UI_SetRect (create->control, (ui_edges_t){1, 0, 1, 0}, (ui_edges_t){-28, 4, -4, NP_TITLE_HEIGHT - 3});
	UI_SetTooltip (create->control, "Create a node, or place a template");
	np.tree_scroll = UI_Add (hierarchy, UI_SCROLL, "");
	np.tree_back = np.tree_scroll ? UI_Add (np.tree_scroll, UI_CUSTOM, "") : NULL;
	np.insp_title = np.tree_back ? Title (inspector, "Inspector") : NULL;
	if (!np.insp_title) return false;
	UI_SetEvent (np.insp_title, TitleEvent, NULL);
	UI_SetRect (np.tree_scroll, (ui_edges_t){0, 0, 1, 1}, (ui_edges_t){1, NP_TITLE_HEIGHT, -1, 0});
	UI_SetPadding (np.tree_scroll, 0);
	UI_SetClipChildren (np.tree_scroll, true);
	UI_SetRect (np.tree_back, (ui_edges_t){0, 0, 1, 1}, (ui_edges_t){0, 0, 0, 0});
	UI_SetEvent (np.tree_back, BackEvent, NULL);
	UI_SetMouseFilter (np.tree_back, UI_MOUSE_STOP);
	np.insp_scroll = UI_Add (inspector, UI_SCROLL, "");
	if (!np.insp_scroll) return false;
	UI_SetRect (np.insp_scroll, (ui_edges_t){0, 0, 1, 1}, (ui_edges_t){1, NP_TITLE_HEIGHT, -1, 0});
	UI_SetPadding (np.insp_scroll, 0);
	UI_SetClipChildren (np.insp_scroll, true);
	UI_SetMouseFilter (np.insp_scroll, UI_MOUSE_STOP);
	np.menu = UI_Add (inspector, UI_MENU, "");
	if (!np.menu) return false;
	UI_SetPadding (np.menu, 4);
	np.built = true;
	EditorNodePanels_SetTab (np.tab);
	np.tree_signature[0] = 1; /* nothing matches: built at the first update */
	np.card_signature[0] = 1;
	EditorNodePanels_Update ();
	return true;
}
void EditorNodePanels_Destroy (void)
{
	free (np.scrub_before);
	bool keep[NP_FOLD];
	char names[EDITOR_SCRIPT_MAX][EDITOR_SCRIPT_NAME];
	const int folds = np.script_fold_count;
	memcpy (keep, np.folded, sizeof (keep));
	memcpy (names, np.script_fold_name, sizeof (names));
	memset (&np, 0, sizeof (np));
	memcpy (np.folded, keep, sizeof (keep));
	memcpy (np.script_fold_name, names, sizeof (names));
	np.script_fold_count = folds;
	np.scrub = -1;
	dropdown_field = -1;
}
bool EditorNodePanels_Scrubbing (void) { return np.built && np.scrub >= 0; }
bool EditorNodePanels_CancelEdit (void)
{
	for (int i = 0; i < np.field_count; ++i)
		if (np.fields[i].entered && np.fields[i].edit && np.fields[i].edit == UI_GetFocus (UI_GetContext (np.fields[i].edit))) { np.fields[i].cancel = true; return true; }
	for (int i = 0; i < np.field_count; ++i)
		if (np.fields[i].entered) { np.fields[i].cancel = true; return true; }
	return false;
}
void EditorNodePanels_Update (void)
{
	if (!np.built) return;
	static char tree[NP_SIGNATURE], cards[1024];
	TreeSignature (tree, sizeof (tree));
	if (strcmp (tree, np.tree_signature) && !np.dragging)
	{
		memcpy (np.tree_signature, tree, sizeof (tree));
		BuildTree ();
	}
	/* A node may be gone; then nothing is selected. */
	if (EditorNodeInspector_Selected () != EDITOR_NODE_NONE && !Selected ()) EditorNodeInspector_Select (EDITOR_NODE_NONE);
	CardSignature (cards, sizeof (cards));
	bool typing = false;
	for (int i = 0; i < np.field_count; ++i) typing |= np.fields[i].entered;
	if (strcmp (cards, np.card_signature) && np.scrub < 0)
	{
		/* A field being typed in for the node still shown is not lost: the
		 * card is made again once it is left. Another node drops it. */
		const bool same_node = strtoul (cards, NULL, 10) == strtoul (np.card_signature, NULL, 10);
		if (!(typing && same_node))
		{
			memcpy (np.card_signature, cards, sizeof (cards));
			BuildInspector ();
		}
	}
	/* Values follow the document, but not under the caret or a scrub. */
	for (int i = 0; i < np.field_count; ++i)
	{
		np_field_t *f = &np.fields[i];
		if (f->entered || np.scrub == i) continue;
		char shown[160];
		FieldText (f, shown, sizeof (shown));
		if (f->edit && strcmp (UI_GetText (f->edit), shown)) UI_SetText (f->edit, shown);
		if (f->kind == NP_CHECK && f->button) UI_SetChecked (f->button, !strcmp (shown, "1"));
	}
}

/* ---- lookups ---- */

ui_control_t *EditorNodePanels_FieldEdit (const char *key, int part)
{
	for (int i = 0; i < np.field_count; ++i)
		if (!strcmp (np.fields[i].key, key) && np.fields[i].part == part) return np.fields[i].edit;
	return NULL;
}
ui_control_t *EditorNodePanels_ScrubHandle (const char *key, int part)
{
	for (int i = 0; i < np.field_count; ++i)
		if (!strcmp (np.fields[i].key, key) && np.fields[i].part == part) return np.fields[i].handle;
	return NULL;
}
ui_control_t *EditorNodePanels_Dropdown (const char *key)
{
	for (int i = 0; i < np.field_count; ++i)
		if (!strcmp (np.fields[i].key, key) && np.fields[i].kind == NP_DROPDOWN) return np.fields[i].button;
	return NULL;
}
ui_control_t *EditorNodePanels_Checkbox (const char *key)
{
	for (int i = 0; i < np.field_count; ++i)
		if (!strcmp (np.fields[i].key, key) && np.fields[i].kind == NP_CHECK) return np.fields[i].button;
	return NULL;
}
ui_control_t *EditorNodePanels_Row (editor_node_id_t id)
{
	for (int i = 0; i < np.row_count; ++i)
		if (np.rows[i].id == id) return np.rows[i].row;
	return NULL;
}
ui_control_t *EditorNodePanels_Button (const char *name)
{
	for (int i = 0; i < np.button_count; ++i)
		if (!strcmp (np.buttons[i].name, name)) return np.buttons[i].control;
	if (!strncmp (name, "fold:", 5))
		for (int i = 0; i < np.card_count; ++i)
			if (!strcmp (np.card_titles[i], name + 5)) return np.card_headers[i];
	return NULL;
}
ui_control_t *EditorNodePanels_MenuItem (const char *label)
{
	if (!np.menu || !UI_IsMenuOpen (np.menu)) return NULL;
	for (int i = 0; i < np.choice_count; ++i)
		if (np.menu_items[i] && !strcmp (UI_GetText (np.menu_items[i]), label)) return np.menu_items[i];
	return NULL;
}
size_t EditorNodePanels_Cards (const char *titles[], size_t max)
{
	size_t n = 0;
	for (int i = 0; i < np.card_count && n < max; ++i) titles[n++] = np.card_titles[i];
	return n;
}
