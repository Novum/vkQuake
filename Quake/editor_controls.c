/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Editor-facing adapter for the renderer-independent retained control tree. */
#include "quakedef.h"
#include "editor_ui.h"
#include "editor_controls.h"
#include "editor_dialogs.h"
#include "ui_control.h"
#include "editor_node_ui.h"
#include "editor_node_fields.h"
#include "editor_node_inspector.h"
#include "editor_node_panels.h"
#include "q_ctype.h"
#include <stdint.h>
#include <limits.h>
#include <math.h>

#define EDITOR_MENU_ITEMS 64
#define EDITOR_TOOL_BUTTONS 7
#define EDITOR_CONTEXT_ITEMS 10
#define EDITOR_CONTEXT_GROUPS 3
/* Sizes in interface units; see editor_controls.h. */
static const editor_chrome_t default_chrome = {24, 22, 220, 300, 900, 30};
static editor_chrome_t chrome = {24, 22, 220, 300, 900, 30};
/* A row of the inspector's list of properties: a heading (no entity), a
 * property of an entity, or, with no key, the row that adds one. */
#define EDITOR_PROPERTY_ROWS	   48
#define EDITOR_PROPERTY_ROW_HEIGHT 24.0f
typedef struct
{
	ui_control_t	*row, *label, *edit;
	int				 entity;
	editor_node_id_t node; /* a field of this node of the node document, not an entity's */
	char			 key[64];
} editor_property_row_t;
static struct
{
	ui_context_t *context;
	ui_control_t *bar, *views[4];
	ui_control_t *menubar, *tools, *status, *status_message, *status_info, *document;
	qboolean menu_shown[EDITOR_MENU_ITEMS];
	/* The rule above each item's group, if any, so an empty group hides it. */
	ui_control_t *menu_rule[EDITOR_MENU_ITEMS];
	ui_control_t *menu_items[EDITOR_MENU_ITEMS], *tool_buttons[EDITOR_TOOL_BUTTONS];
	const editor_action_t *menu_actions[EDITOR_MENU_ITEMS], *tool_actions[EDITOR_TOOL_BUTTONS];
	ui_control_t *menus[16];
	int menu_item_count, menu_count;
	qboolean docked;
	ui_control_t *inspector, *inspector_selection, *collision, *stop_player, *automap, *character, *inspector_hint;
	ui_control_t *script_label, *script_edit;
	ui_control_t *model_add_label, *model_add_path, *model_add;
	ui_control_t *model_labels[6], *model_fields[6];
	ui_control_t *light_label, *light_labels[3], *light_fields[3], *light_swatch;
	/* Every other property of what is selected, a row each. */
	ui_control_t		 *properties;
	editor_property_row_t property_rows[EDITOR_PROPERTY_ROWS];
	int					  property_count;
	cb_context_t *cbx;
	int width, height, view;
	float scale;
	ui_theme_t theme;
	unsigned int captured;
	qboolean escape_capture;
	qboolean inspector_open, inspector_visible, inspector_release, inspector_press_valid;
	/* The menu a right click in the scene opens, and where it was opened. */
	ui_control_t *context_menu, *context_items[EDITOR_CONTEXT_ITEMS], *context_rules[EDITOR_CONTEXT_GROUPS];
	const editor_action_t *context_actions[EDITOR_CONTEXT_ITEMS];
	int context_groups[EDITOR_CONTEXT_ITEMS], context_item_count, context_x, context_y;
	editor_inspector_state_t selection, inspector_press;
	editor_inspector_state_t script_focus;
	editor_inspector_state_t model_focus[6];
	editor_inspector_state_t light_focus[3];
	/* The node panels: the Hierarchy at the left and the Inspector's cards
	 * in the dock, whose second tab ("Map") is the map's own inspector. */
	ui_control_t *hierarchy, *node_inspector, *play;
	qboolean panels;
	int tab;
	editor_node_id_t last_node;
} controls = {.view = -1, .scale = 1};

/* The control tree is laid out in interface units; EditorUI_Scale converts
 * them to pixels here and pointer positions back in the input functions. */
#define EDITOR_CONTROLS_EM 11.0f
static float EditorControls_Pixel (float units) { return floorf (units * controls.scale + 0.5f); }
static void EditorControls_Rect (void *user, ui_rect_t rect, ui_rect_t clip, ui_color_t color)
{
	(void)user; if (!controls.cbx) return;
	float left = q_max (rect.x, clip.x), top = q_max (rect.y, clip.y);
	float right = q_min (rect.x + rect.width, clip.x + clip.width);
	float bottom = q_min (rect.y + rect.height, clip.y + clip.height);
	if (!(right > left) || !(bottom > top)) return;
	/* Snap edges to whole pixels, keeping thin lines at least one pixel. */
	float x0 = EditorControls_Pixel (left), y0 = EditorControls_Pixel (top);
	float x1 = q_max (x0 + 1, EditorControls_Pixel (right)), y1 = q_max (y0 + 1, EditorControls_Pixel (bottom));
	Draw_FillRGBA (controls.cbx, x0, y0, x1 - x0, y1 - y0, color.r, color.g, color.b, color.a);
}
static void EditorControls_Text (void *user, float x, float y, const char *text, ui_rect_t clip, ui_color_t color)
{
	(void)user; if (!controls.cbx || !text) return;
	const float s = controls.scale, pixels[4] = {clip.x * s, clip.y * s, clip.width * s, clip.height * s};
	Draw_UIText (controls.cbx, x * s, y * s, EDITOR_CONTROLS_EM * s, text, pixels, color.r, color.g, color.b, color.a);
}
/* A picture in a grid: a material's thumbnail, as large as fits the cell's
 * square without changing its proportions; a dark square until it is made. */
static void EditorControls_Image (void *user, int image, ui_rect_t rect, ui_rect_t clip)
{
	(void)user; if (!controls.cbx) return;
	const float s = controls.scale, pixels[4] = {clip.x * s, clip.y * s, clip.width * s, clip.height * s};
	void *texture = EditorDialogs_MaterialTexture (image);
	if (texture) Draw_UITexture (controls.cbx, texture, rect.x * s, rect.y * s, rect.width * s, rect.height * s, pixels);
	else EditorControls_Rect (user, rect, clip, (ui_color_t){0.10f, 0.11f, 0.13f, 1});
}
static float EditorControls_TextWidth (void *user, const char *text, size_t length)
{
	(void)user;
	/* Measured at the drawn size so layout matches the glyphs at any scale. */
	return Draw_UITextWidth (text, length, EDITOR_CONTROLS_EM * controls.scale) / controls.scale;
}
static float EditorControls_LineHeight (void)
{ return ceilf (Draw_UILineHeight (EDITOR_CONTROLS_EM * controls.scale) / controls.scale); }
static void EditorControls_ViewAction (ui_control_t *control, void *user)
{
	(void)control;
	EditorUI_SetView ((editor_ui_view_t)((intptr_t)user - 1));
}
static void EditorControls_CollisionAction (ui_control_t *control, void *user)
{
	(void)user;
	const editor_inspector_state_t *selection = &controls.selection;
	if (controls.inspector_release)
	{
		if (!controls.inspector_press_valid)
		{
			UI_SetChecked (control, controls.selection.collision_enabled);
			return;
		}
		selection = &controls.inspector_press;
	}
	if (!EditorUI_SetInspectorCollision (selection, UI_IsChecked (control)))
	{
		editor_inspector_state_t current; EditorUI_GetInspectorState (&current);
		UI_SetChecked (control, current.collision_enabled);
	}
}
static void EditorControls_StopPlayerAction (ui_control_t *control, void *user)
{
	(void)user;
	const editor_inspector_state_t *selection = &controls.selection;
	if (controls.inspector_release)
	{
		if (!controls.inspector_press_valid)
		{
			UI_SetChecked (control, controls.selection.stop_player);
			return;
		}
		selection = &controls.inspector_press;
	}
	if (!EditorUI_SetInspectorStopPlayer (selection, UI_IsChecked (control)))
	{
		editor_inspector_state_t current; EditorUI_GetInspectorState (&current);
		UI_SetChecked (control, current.stop_player);
	}
}
static void EditorControls_AutomapAction (ui_control_t *control, void *user)
{
	(void)user;
	const editor_inspector_state_t *selection = &controls.selection;
	if (controls.inspector_release)
	{
		if (!controls.inspector_press_valid)
		{
			UI_SetChecked (control, controls.selection.automap_enabled);
			return;
		}
		selection = &controls.inspector_press;
	}
	if (!EditorUI_SetInspectorAutomap (selection, UI_IsChecked (control)))
	{
		editor_inspector_state_t current; EditorUI_GetInspectorState (&current);
		UI_SetChecked (control, current.automap_enabled);
	}
}
static void EditorControls_CharacterAction (ui_control_t *control, void *user)
{
	(void)user;
	const editor_inspector_state_t *selection = &controls.selection;
	if (controls.inspector_release)
	{
		if (!controls.inspector_press_valid)
		{
			UI_SetChecked (control, controls.selection.model.character);
			return;
		}
		selection = &controls.inspector_press;
	}
	if (!EditorUI_SetInspectorCharacter (selection, UI_IsChecked (control)))
	{
		editor_inspector_state_t current; EditorUI_GetInspectorState (&current);
		UI_SetChecked (control, current.kind == EDITOR_INSPECT_MODEL && current.model.character);
	}
}
static bool EditorControls_ScriptEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control; (void)user;
	if (event->type == UI_EVENT_FOCUS_IN) controls.script_focus = controls.selection;
	return false;
}
static void EditorControls_ScriptAction (ui_control_t *control, void *user)
{
	(void)user;
	if (EditorUI_SetInspectorScript (&controls.script_focus, UI_GetText (control)))
	{
		EditorUI_GetInspectorState (&controls.selection);
		controls.script_focus = controls.selection;
		UI_Focus (controls.context, NULL);
	}
}
static bool EditorControls_ModelEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control; unsigned field=(unsigned)(uintptr_t)user;
	if(event->type==UI_EVENT_FOCUS_IN && field<6) controls.model_focus[field]=controls.selection;
	return false;
}
static qboolean EditorControls_Numbers (const char *text,double *out,unsigned count)
{
	for(unsigned i=0;i<count;++i)
	{
		char *end;out[i]=strtod(text,&end);
		if(end==text || !isfinite(out[i]))return false;
		text=end;
	}
	while(*text==' ' || *text=='\t')++text;
	return !*text;
}
static bool EditorControls_LightEvent (ui_control_t *control, const ui_event_t *event, void *user)
{
	(void)control; unsigned channel = (unsigned)(uintptr_t)user;
	if (event->type == UI_EVENT_FOCUS_IN && channel < 3) controls.light_focus[channel] = controls.selection;
	return false;
}
static void EditorControls_LightAction (ui_control_t *control, void *user)
{
	unsigned channel = (unsigned)(uintptr_t)user;
	if (channel >= 3) return;
	double value, rgb[3];
	if (!EditorControls_Numbers (UI_GetText (control), &value, 1) || value < 0 || value > 255)
	{ EditorUI_SetStatus ("Light RGB channels must be between 0 and 255"); return; }
	memcpy (rgb, controls.light_focus[channel].light_color, sizeof (rgb));
	rgb[channel] = value / 255;
	if (EditorUI_SetInspectorLightColor (&controls.light_focus[channel], rgb))
	{
		EditorUI_GetInspectorState (&controls.selection);
		UI_Focus (controls.context, NULL);
	}
}
static void EditorControls_LightSwatch (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control; (void)user;
	EditorControls_Rect (NULL, rect, clip, (ui_color_t){0.7f, 0.7f, 0.7f, 1});
	rect.x += 1; rect.y += 1; rect.width -= 2; rect.height -= 2;
	EditorControls_Rect (NULL, rect, clip, (ui_color_t){
		(float)controls.selection.light_color[0], (float)controls.selection.light_color[1], (float)controls.selection.light_color[2], 1});
}
static void EditorControls_ModelAction (ui_control_t *control,void *user)
{
	unsigned field=(unsigned)(uintptr_t)user;
	if(field>=6)return;
	editor_map_model_t model=controls.model_focus[field].model;const char *text=UI_GetText(control);
	qboolean valid=true;
	if(field==0)
	{
		if(strlen(text)>=sizeof(model.model))valid=false;
		else q_strlcpy(model.model,text,sizeof(model.model));
	}
	else if(field==1)valid=EditorControls_Numbers(text,model.origin,3);
	else if(field==2)valid=EditorControls_Numbers(text,model.angles,3);
	else if(field==3)valid=EditorControls_Numbers(text,&model.modelscale,1);
	else if(field==5)
	{
		/* The colour on the Tab map: red, green and blue, or nothing for the map's own. */
		double rgb[3];const char *rest=text;
		while(*rest==' ' || *rest=='\t')++rest;
		if(!*rest)model.automap_color=-1;
		else
		{
			valid=EditorControls_Numbers(text,rgb,3);model.automap_color=0;
			for(unsigned c=0;valid && c<3;++c)
			{
				valid=rgb[c]>=0 && rgb[c]<=255 && floor(rgb[c])==rgb[c];
				model.automap_color=model.automap_color<<8|(int)rgb[c];
			}
			if(!valid){EditorUI_SetStatus("Map colour is red, green and blue, each 0 to 255, or nothing");return;}
		}
	}
	else
	{
		double skin;valid=EditorControls_Numbers(text,&skin,1) && skin>=0 && skin<=INT_MAX && floor(skin)==skin;
		if(valid)model.skin=(int)skin;
	}
	if(!valid){EditorUI_SetStatus("Model field needs a valid numeric value or model path");return;}
	if(EditorUI_SetInspectorModel(&controls.model_focus[field],&model))
	{
		EditorUI_GetInspectorState(&controls.selection);UI_Focus(controls.context,NULL);
	}
}
/* Enter in a property's field: what was typed becomes the property, tidied
 * by its kind; an empty field removes it. The row that adds a property
 * takes its name, a space, and its value. A refusal leaves the text to be
 * mended, with the reason on the status line. */
/* Enter in a node's field: the same, through the node's checked fields, as
 * one undo step. The adding row takes a field's name and its value. */
static void EditorControls_NodeFieldAction (ui_control_t *control, const editor_property_row_t *row, const char *text)
{
	char key[64], error[160], note[96], message[256];
	const char *value = text;
	if (*row->key) q_strlcpy (key, row->key, sizeof (key));
	else
	{
		size_t length = 0;
		while (*text == ' ') ++text;
		while (text[length] && text[length] != ' ' && length < sizeof (key) - 1) { key[length] = text[length]; ++length; }
		key[length] = 0;
		value = text + length;
		if (!*key || text[length] != ' ') { EditorUI_SetStatus ("Type the field's name (such as joint.axis), a space, and its value"); return; }
	}
	if (!EditorNodeUI_SetField (row->node, key, value, error, sizeof (error), note, sizeof (note))) { EditorUI_SetStatus (error); return; }
	if (*note) q_snprintf (message, sizeof (message), "%s set (%s)", key, note);
	else q_snprintf (message, sizeof (message), "%s set", key);
	EditorUI_SetStatus (message);
	if (!*row->key) UI_SetText (control, "");
	UI_Focus (controls.context, NULL);
}
static void EditorControls_PropertyAction (ui_control_t *control, void *user)
{
	const unsigned index = (unsigned)(uintptr_t)user;
	if (index >= (unsigned)controls.property_count) return;
	const editor_property_row_t *row = &controls.property_rows[index];
	const char *text = UI_GetText (control);
	if (row->node != EDITOR_NODE_NONE)
	{
		EditorControls_NodeFieldAction (control, row, text);
		return;
	}
	if (row->entity < 0) return;
	if (*row->key)
	{
		if (EditorUI_SetEntityProperty (row->entity, row->key, text)) UI_Focus (controls.context, NULL);
		return;
	}
	char key[64]; size_t length = 0;
	while (*text == ' ') ++text;
	while (text[length] && text[length] != ' ' && length < sizeof (key) - 1) { key[length] = text[length]; ++length; }
	key[length] = 0;
	const char *value = text + length;
	while (*value == ' ') ++value;
	if (!*key || !*value || text[length] != ' ') { EditorUI_SetStatus ("Type the property's name, a space, and its value"); return; }
	if (EditorUI_SetEntityProperty (row->entity, key, value)) { UI_SetText (control, ""); UI_Focus (controls.context, NULL); }
}
/* Make one row show a property (or, without an edit, a heading). A field
 * the user is typing in keeps its text, unless the row now stands for
 * something else. */
static void EditorControls_Row (int index, int entity, editor_node_id_t node, const char *key, const char *label, const char *value, const char *hint)
{
	editor_property_row_t *row = &controls.property_rows[index];
	const qboolean same = row->entity == entity && row->node == node && !strcmp (row->key, key);
	const qboolean typing = UI_GetFocus (controls.context) == row->edit;
	const qboolean editable = entity >= 0 || node != EDITOR_NODE_NONE;
	if (typing && !same) UI_Focus (controls.context, NULL);
	row->entity = entity; row->node = node; q_strlcpy (row->key, key, sizeof (row->key));
	UI_SetVisible (row->row, true); UI_SetVisible (row->edit, editable);
	if (strcmp (UI_GetText (row->label), label)) UI_SetText (row->label, label);
	UI_SetTooltip (row->label, hint); UI_SetTooltip (row->edit, hint);
	if (editable && (!typing || !same) && *key && strcmp (UI_GetText (row->edit), value)) UI_SetText (row->edit, value);
	if (editable && !*key && !same) UI_SetText (row->edit, "");
}
static void EditorControls_PropertyRow (int index, int entity, const char *key, const char *label, const char *value, const char *hint)
{
	EditorControls_Row (index, entity, EDITOR_NODE_NONE, key, label, value, hint);
}
/* The selected node's fields, first: a heading, each field it has, and a row
 * to set any other (which adds its component). */
static int EditorControls_NodeRows (int used)
{
	const editor_document_t *doc = EditorNodeUI_Document ();
	const editor_node_id_t	 id = EditorNodeInspector_Selected ();
	const editor_node_t		*node = id != EDITOR_NODE_NONE ? EditorNode_Get ((editor_document_t *)doc, id) : NULL;
	if (!node || used + 3 > EDITOR_PROPERTY_ROWS) return used;
	char heading[96];
	q_snprintf (heading, sizeof (heading), "Node %u %s", (unsigned)id, node->name ? node->name : "");
	EditorControls_Row (used++, -1, EDITOR_NODE_NONE, "", heading, "", "");
	for (size_t i = 0; i < EditorNodeFields_Count () && used + 1 < EDITOR_PROPERTY_ROWS; ++i)
	{
		const editor_node_field_t *field = EditorNodeFields_At (i);
		char value[256];
		if (!EditorNodeFields_Get (doc, id, field->key, value, sizeof (value))) continue;
		EditorControls_Row (used++, -1, id, field->key, field->label, value, field->hint);
	}
	EditorControls_Row (used++, -1, id, "", "Set field", "", "Any node field: its name, a space, and its value, such as model.path progs/door.mdl. Enter sets it.");
	return used;
}
/* List the properties of the entities the inspector is about: for each, a
 * heading, the properties its kind is known to have (with the game's
 * default for one it does not say), whatever else it carries, and a row to
 * add one. Returns the height of the list. */
static float EditorControls_RefreshProperties (void)
{
	/* Docked, a node is edited on its cards; floating, here. */
	int entities[2], used = controls.properties && !(controls.panels && controls.docked) ? EditorControls_NodeRows (0) : 0;
	const int count = controls.properties ? EditorUI_PropertyEntities (entities) : 0;
	for (int e = 0; e < count; ++e)
	{
		const editor_map_entity_t *entity = EditorUI_Entity (entities[e]);
		const editor_schema_t *schema = EditorSchema_ForClass (EditorMap_GetProperty (entity, "classname"));
		/* Room for the heading, at least one property and the adding row. */
		if (used + 3 > EDITOR_PROPERTY_ROWS) break;
		EditorControls_PropertyRow (used++, -1, "", schema->title, "", "");
		for (size_t i = 0; i < schema->count && used + 1 < EDITOR_PROPERTY_ROWS; ++i)
			EditorControls_PropertyRow (used++, entities[e], schema->props[i].key, schema->props[i].label, EditorSchema_Value (&schema->props[i], entity, NULL), schema->props[i].hint);
		for (size_t i = 0; i < entity->num_properties && used + 1 < EDITOR_PROPERTY_ROWS; ++i)
		{
			const char *key = entity->properties[i].key;
			if (EditorSchema_Hidden (schema, key) || EditorSchema_Find (schema, key) || !EditorSchema_ValidKey (key)) continue;
			EditorControls_PropertyRow (used++, entities[e], key, key, entity->properties[i].value, "A property the editor has no name for, as the map file has it.");
		}
		EditorControls_PropertyRow (used++, entities[e], "", "Add property", "", "A new property: its name, a space, and its value. Enter adds it.");
	}
	for (int i = used; i < controls.property_count; ++i)
	{
		editor_property_row_t *row = &controls.property_rows[i];
		if (UI_GetFocus (controls.context) == row->edit) UI_Focus (controls.context, NULL);
		UI_SetVisible (row->row, false); row->entity = -1; row->node = EDITOR_NODE_NONE; row->key[0] = 0;
	}
	controls.property_count = used;
	return (float)used * EDITOR_PROPERTY_ROW_HEIGHT;
}
static void EditorControls_AddModel (ui_control_t *control,void *user)
{
	(void)control;(void)user;
	if(EditorUI_CreateModel(UI_GetText(controls.model_add_path)))UI_Focus(controls.context,NULL);
}
/* "Label (Shortcut)" for a registered action; nothing if it is unknown. */
static void EditorControls_ActionTooltip (ui_control_t *control, const char *id)
{
	const editor_action_t *action = EditorActions_Find (id);
	if (!action) return;
	char shortcut[32], text[96];
	if (EditorUI_FormatShortcut (action, 0, shortcut, sizeof (shortcut))) q_snprintf (text, sizeof (text), "%s (%s)", action->label, shortcut);
	else q_strlcpy (text, action->label, sizeof (text));
	UI_SetTooltip (control, text);
}
/* Menu items and tool buttons run a registered action. */
static void EditorControls_RunAction (ui_control_t *control, void *user)
{
	(void)control; EditorActions_Run ((const editor_action_t *)user);
}
/* One menu per distinct menu name, in registration order, holding that
 * menu's actions. A rule separates actions whose identifiers have different
 * prefixes, such as tool.* and face.* in Tools. */
static qboolean EditorControls_CreateMenus (void)
{
	ui_control_t **menus = controls.menus, *rule[16]; const char *names[16], *last_prefix[16]; int count = 0;
	controls.menubar = UI_Add (UI_Root (controls.context), UI_MENU_BAR, "");
	if (!controls.menubar) return false;
	UI_SetPadding (controls.menubar, 0); UI_SetSpacing (controls.menubar, 0);
	for (size_t i = 0; i < EditorActions_Count (); ++i)
	{
		const editor_action_t *action = EditorActions_Get (i);
		if (!action->menu || controls.menu_item_count == EDITOR_MENU_ITEMS) continue;
		int m = 0; while (m < count && strcmp (names[m], action->menu)) ++m;
		if (m == count)
		{
			if (count == (int)countof (controls.menus)) continue;
			menus[m] = UI_Add (controls.menubar, UI_MENU, action->menu);
			if (!menus[m]) return false;
			UI_SetPadding (menus[m], 4);
			names[m] = action->menu; last_prefix[m] = NULL; rule[m] = NULL; controls.menu_count = ++count;
		}
		const char *dot = strchr (action->id, '.'); size_t prefix = dot ? (size_t)(dot - action->id) : strlen (action->id);
		if (last_prefix[m] && (strncmp (last_prefix[m], action->id, prefix) || last_prefix[m][prefix] != '.') &&
			!(rule[m] = UI_Add (menus[m], UI_SEPARATOR, ""))) return false;
		last_prefix[m] = action->id;
		ui_control_t *item = UI_Add (menus[m], UI_MENU_ITEM, action->label);
		if (!item) return false;
		char shortcut[32];
		if (EditorUI_FormatShortcut (action, 0, shortcut, sizeof (shortcut))) UI_SetDetail (item, shortcut);
		UI_SetPadding (item, 4); UI_SetSpacing (item, 4); UI_SetAction (item, EditorControls_RunAction, (void *)action);
		controls.menu_shown[controls.menu_item_count] = true; controls.menu_rule[controls.menu_item_count] = rule[m];
		controls.menu_items[controls.menu_item_count] = item; controls.menu_actions[controls.menu_item_count++] = action;
	}
	/* The document's name, with a mark while it has unsaved changes. */
	controls.document = UI_Add (controls.menubar, UI_LABEL, "");
	return controls.document != NULL;
}
/* A command chosen from the scene's context menu acts where the menu was opened. */
static void EditorControls_RunContextAction (ui_control_t *control, void *user)
{
	(void)control; EditorUI_RunActionAt ((const editor_action_t *)user, controls.context_x, controls.context_y);
}
/* Three groups: what applies to the selection, what can be put here, and
 * selecting. Opening it shows the commands that can run at that moment;
 * those for the selection need one, and Cycle Sector Type a sector. Their
 * keys still answer with a message when there is nothing to act on. */
static qboolean EditorControls_CreateContextMenu (void)
{
	static const struct { const char *id, *label; int group; } items[EDITOR_CONTEXT_ITEMS] = {
		{"edit.duplicate", NULL, 0}, {"edit.delete", NULL, 0}, {"edit.merge", NULL, 0}, {"edit.reference", NULL, 0}, {"sector.cycle_type", NULL, 0},
		{"create.light", "Add Light Here", 1}, {"create.spawn", "Put Player Start Here", 1}, {"create.node", "Create Node Here", 1},
		{"edit.select_all", NULL, 2}, {"edit.select_none", NULL, 2}};
	controls.context_menu = UI_Add (UI_Root (controls.context), UI_MENU, "");
	if (!controls.context_menu) return false;
	UI_SetPadding (controls.context_menu, 4);
	for (int i = 0, group = 0; i < EDITOR_CONTEXT_ITEMS; ++i)
	{
		const editor_action_t *action = EditorActions_Find (items[i].id);
		if (!action) continue;
		if (items[i].group != group)
		{
			group = items[i].group;
			if (!(controls.context_rules[group] = UI_Add (controls.context_menu, UI_SEPARATOR, ""))) return false;
		}
		ui_control_t *item = UI_Add (controls.context_menu, UI_MENU_ITEM, items[i].label ? items[i].label : action->label);
		if (!item) return false;
		char shortcut[32];
		if (EditorUI_FormatShortcut (action, 0, shortcut, sizeof (shortcut))) UI_SetDetail (item, shortcut);
		UI_SetPadding (item, 4); UI_SetSpacing (item, 4); UI_SetAction (item, EditorControls_RunContextAction, (void *)action);
		controls.context_items[controls.context_item_count] = item; controls.context_actions[controls.context_item_count] = action;
		controls.context_groups[controls.context_item_count++] = group;
	}
	return true;
}
qboolean EditorControls_OpenContextMenu (int x, int y)
{
	if (!controls.context || !controls.context_menu) return false;
	qboolean any[EDITOR_CONTEXT_GROUPS] = {false}, earlier = false;
	editor_inspector_state_t selection; EditorUI_GetInspectorState (&selection);
	const qboolean sector = selection.kind >= EDITOR_INSPECT_WORLD && selection.kind <= EDITOR_INSPECT_MOVABLE;
	for (int i = 0; i < controls.context_item_count; ++i)
	{
		const editor_action_t *action = controls.context_actions[i];
		const qboolean enabled = EditorActions_Enabled (action) && (controls.context_groups[i] != 0 || selection.count > 0) &&
			(strcmp (action->id, "sector.cycle_type") || sector);
		UI_SetVisible (controls.context_items[i], enabled); any[controls.context_groups[i]] |= enabled;
	}
	/* A rule only between two groups that both show something. */
	for (int group = 0; group < EDITOR_CONTEXT_GROUPS; ++group)
	{
		if (controls.context_rules[group]) UI_SetVisible (controls.context_rules[group], any[group] && earlier);
		earlier |= any[group];
	}
	if (!earlier) return false;
	controls.context_x = x; controls.context_y = y;
	return UI_OpenMenuAt (controls.context_menu, x / controls.scale, y / controls.scale);
}
/* The pointer is over a control or a menu is open: not over the scene itself. */
qboolean EditorControls_PointerBusy (void)
{ return controls.context && (UI_GetModal (controls.context) != NULL || UI_GetHover (controls.context) != NULL); }
/* The Play button: a triangle before its word. */
static void EditorControls_PlayDraw (ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user)
{
	(void)control; (void)user;
	const float h = 10, x = rect.x + 12, y = rect.y + floorf ((rect.height - h) * 0.5f);
	for (int i = 0; i < 5; ++i)
		EditorControls_Rect (NULL, (ui_rect_t){x + i * 2, y + i, 2, h - 2 * i}, clip, (ui_color_t){0.45f, 0.80f, 0.45f, 1});
}
/* The toolbar under the menus: the tools at the left, Play in the middle. */
static qboolean EditorControls_CreateTools (void)
{
	static const struct { const char *id, *label; } tools[EDITOR_TOOL_BUTTONS] = {
		{"tool.select", "Select"}, {"tool.box", "Box"}, {"tool.face", "Face"}, {"tool.vertex", "Vertex"}, {"tool.edge", "Edge"}, {"tool.knife", "Knife"},
		{"tool.merge_vertices", "Merge"}};
	controls.tools = UI_Add (UI_Root (controls.context), UI_PANEL, "");
	if (!controls.tools) return false;
	UI_SetPadding (controls.tools, 0); UI_SetMouseFilter (controls.tools, UI_MOUSE_STOP);
	for (int i = 0; i < EDITOR_TOOL_BUTTONS; ++i)
	{
		ui_control_t *button = UI_Add (controls.tools, UI_BUTTON, tools[i].label);
		if (!button) return false;
		UI_SetRect (button, (ui_edges_t){0, 0, 0, 1}, (ui_edges_t){6 + i * 58.0f, 4, 62 + i * 58.0f, -4});
		controls.tool_buttons[i] = button; controls.tool_actions[i] = EditorActions_Find (tools[i].id);
		if (controls.tool_actions[i]) UI_SetAction (button, EditorControls_RunAction, (void *)controls.tool_actions[i]);
		EditorControls_ActionTooltip (button, tools[i].id);
	}
	const editor_action_t *play = EditorActions_Find ("map.play");
	controls.play = UI_Add (controls.tools, UI_BUTTON, "   Play");
	if (!controls.play) return false;
	UI_SetRect (controls.play, (ui_edges_t){0.5f, 0, 0.5f, 1}, (ui_edges_t){-38, 4, 38, -4});
	UI_SetDraw (controls.play, EditorControls_PlayDraw, NULL);
	if (play) UI_SetAction (controls.play, EditorControls_RunAction, (void *)play);
	EditorControls_ActionTooltip (controls.play, "map.play");
	return true;
}
/* What the node panels need of the editor. */
static void EditorControls_PanelRect (void *user, ui_rect_t rect, ui_rect_t clip, ui_color_t color) { EditorControls_Rect (user, rect, clip, color); }
static float EditorControls_PanelTextWidth (void *user, const char *text) { return EditorControls_TextWidth (user, text, strlen (text)); }
static float EditorControls_PanelLineHeight (void *user) { (void)user; return EditorControls_LineHeight (); }
static void EditorControls_PanelStatus (void *user, const char *text) { (void)user; EditorUI_SetStatus (text); }
static bool EditorControls_PanelPlace (void *user, float origin[3])
{
	(void)user; vec3_t point;
	if (!EditorUI_NodePlacement (point)) return false;
	VectorCopy (point, origin); return true;
}
static void EditorControls_PanelSelected (void *user, editor_node_id_t id) { (void)user; EditorUI_SelectNode (id); }
static size_t EditorControls_PanelModels (void *user, char paths[][EDITOR_NODE_PANELS_PATH], size_t max)
{
	(void)user; const editor_ui_adapter_t *api = EditorUI_Adapter ();
	return api->node_models ? api->node_models (api->context, paths, max) : 0;
}
static size_t EditorControls_PanelBrushRefs (void *user, char names[][EDITOR_NODE_PANELS_PATH], size_t max)
{
	(void)user; const editor_ui_adapter_t *api = EditorUI_Adapter ();
	return api->node_brush_refs ? api->node_brush_refs (api->context, names, max) : 0;
}
static size_t EditorControls_PanelTemplates (void *user, char names[][EDITOR_NODE_PANELS_PATH], size_t max)
{
	(void)user; const editor_ui_adapter_t *api = EditorUI_Adapter ();
	return api->node_templates ? api->node_templates (api->context, names, max) : 0;
}
static editor_node_id_t EditorControls_PanelPlaceTemplate (void *user, const char *name, const float origin[3])
{
	(void)user; const editor_ui_adapter_t *api = EditorUI_Adapter ();
	return api->node_place_template ? api->node_place_template (api->context, name, origin) : EDITOR_NODE_NONE;
}
static bool EditorControls_PanelSaveTemplate (void *user, editor_node_id_t id, const char *name)
{
	(void)user; const editor_ui_adapter_t *api = EditorUI_Adapter ();
	return api->node_save_template && api->node_save_template (api->context, id, name);
}
static void EditorControls_PanelTab (void *user, int tab) { (void)user; controls.tab = tab; controls.width = -1; }
static qboolean EditorControls_CreatePanels (void)
{
	controls.hierarchy = UI_Add (UI_Root (controls.context), UI_PANEL, "");
	controls.node_inspector = UI_Add (UI_Root (controls.context), UI_PANEL, "");
	if (!controls.hierarchy || !controls.node_inspector) return false;
	UI_SetMouseFilter (controls.hierarchy, UI_MOUSE_STOP); UI_SetMouseFilter (controls.node_inspector, UI_MOUSE_STOP);
	UI_SetClipChildren (controls.hierarchy, true); UI_SetClipChildren (controls.node_inspector, true);
	const editor_ui_adapter_t *api = EditorUI_Adapter ();
	editor_node_panels_host_t host = {
		.rect = EditorControls_PanelRect, .text = EditorControls_Text, .text_width = EditorControls_PanelTextWidth,
		.line_height = EditorControls_PanelLineHeight, .status = EditorControls_PanelStatus, .place = EditorControls_PanelPlace,
		.selected = EditorControls_PanelSelected, .models = EditorControls_PanelModels, .brush_refs = EditorControls_PanelBrushRefs,
		.templates = api->node_templates ? EditorControls_PanelTemplates : NULL,
		.place_template = api->node_place_template ? EditorControls_PanelPlaceTemplate : NULL,
		.save_template = api->node_save_template ? EditorControls_PanelSaveTemplate : NULL,
		.other_tab = "Map Properties", .tab = EditorControls_PanelTab};
	controls.panels = EditorNodePanels_Create (controls.hierarchy, controls.node_inspector, &host);
	/* With no node chosen the dock starts on the map's properties. */
	controls.last_node = EditorNodeInspector_Selected ();
	controls.tab = controls.last_node != EDITOR_NODE_NONE ? 0 : 1;
	if (controls.panels) EditorNodePanels_SetTab (controls.tab);
	return controls.panels;
}
static qboolean EditorControls_CreateStatus (void)
{
	controls.status = UI_Add (UI_Root (controls.context), UI_PANEL, "");
	ui_control_t *row = controls.status ? UI_Add (controls.status, UI_HBOX, "") : NULL;
	controls.status_message = row ? UI_Add (row, UI_LABEL, "") : NULL;
	controls.status_info = row ? UI_Add (row, UI_LABEL, "") : NULL;
	if (!controls.status_info || !controls.status_message) return false;
	UI_SetPadding (controls.status, 0); UI_SetMouseFilter (controls.status, UI_MOUSE_STOP);
	/* The message takes the slack, which puts the info line at the right. */
	UI_SetRect (row, (ui_edges_t){0, 0, 1, 1}, (ui_edges_t){8, 0, -8, 0});
	UI_SetPadding (row, 0); UI_SetSpacing (row, 16); UI_SetClipChildren (row, true);
	UI_SetExpand (controls.status_message, true, false);
	return true;
}
static void EditorControls_Create (void)
{
	if (controls.context) return;
	/* Flat and dark, with one blue for what is chosen, lit or focused. */
	ui_theme_t theme = UI_DefaultTheme ();
	theme.panel = (ui_color_t){0.21f, 0.21f, 0.22f, 0.98f};
	theme.button = (ui_color_t){0.15f, 0.15f, 0.16f, 1};
	theme.button_hover = (ui_color_t){0.27f, 0.27f, 0.29f, 1};
	theme.button_pressed = (ui_color_t){0.11f, 0.11f, 0.12f, 1};
	theme.button_checked = (ui_color_t){0.18f, 0.40f, 0.66f, 1};
	theme.text_dim = (ui_color_t){0.58f, 0.59f, 0.61f, 1};
	theme.selection = (ui_color_t){0.17f, 0.36f, 0.60f, 1};
	theme.focus = (ui_color_t){0.33f, 0.58f, 0.92f, 1};
	theme.check = (ui_color_t){0.33f, 0.58f, 0.92f, 1};
	theme.outline = (ui_color_t){0.11f, 0.11f, 0.12f, 1};
	theme.text = (ui_color_t){0.86f, 0.86f, 0.87f, 1}; theme.padding = 2; theme.spacing = 2;
	controls.scale = EditorUI_Scale ();
	theme.glyph_width = 8; theme.line_height = EditorControls_LineHeight ();
	controls.theme = theme;
	ui_renderer_t renderer = {EditorControls_Rect, EditorControls_Text, EditorControls_TextWidth, EditorControls_Image};
	controls.context = UI_Create (&theme, &renderer, NULL);
	if (!controls.context) return;
	/* The view buttons sit over the right end of the menu bar, so they are
	 * added after it; panels follow, and an open menu draws above them all. */
	if (!EditorControls_CreateMenus () || !EditorControls_CreateTools () || !EditorControls_CreateStatus () ||
		!EditorControls_CreateContextMenu () || !EditorDialogs_Create (controls.context))
	{ EditorControls_SetActive (false); return; }
	controls.bar = UI_Add (UI_Root (controls.context), UI_HBOX, "");
	if (!controls.bar) { EditorControls_SetActive (false); return; }
	UI_SetRect (controls.bar, (ui_edges_t){1, 0, 1, 0}, (ui_edges_t){-300, 3, -4, 23});
	UI_SetPadding (controls.bar, 0); UI_SetSpacing (controls.bar, 2); UI_SetClipChildren (controls.bar, true);
	static const char *const labels[] = {"3D", "TOP", "FRONT", "RIGHT"};
	static const char *const view_actions[] = {"view.perspective", "view.top", "view.front", "view.right"};
	for (int i = 0; i < 4; ++i)
	{
		controls.views[i] = UI_Add (controls.bar, UI_BUTTON, labels[i]);
		if (!controls.views[i]) { EditorControls_SetActive (false); return; }
		EditorControls_ActionTooltip (controls.views[i], view_actions[i]);
		UI_SetMinSize (controls.views[i], 56, 18);
		UI_SetExpand (controls.views[i], true, true);
		UI_SetAction (controls.views[i], EditorControls_ViewAction, (void *)(intptr_t)(i + 1));
	}
	/* Under the map's inspector, which shows over the cards on its tab. */
	if (!EditorControls_CreatePanels ()) { EditorControls_SetActive (false); return; }
	controls.inspector = UI_Add (UI_Root (controls.context), UI_SCROLL, "");
	if (!controls.inspector) { EditorControls_SetActive (false); return; }
	UI_SetRect (controls.inspector, (ui_edges_t){1, 0, 1, 0}, (ui_edges_t){-224, 52, -4, 154});
	UI_SetPadding (controls.inspector, 0); UI_SetClipChildren (controls.inspector, true);
	UI_SetMouseFilter (controls.inspector, UI_MOUSE_STOP);
	ui_control_t *heading = UI_Add (controls.inspector, UI_LABEL, "PROPERTIES");
	controls.inspector_selection = UI_Add (controls.inspector, UI_LABEL, "Nothing selected");
	controls.collision = UI_Add (controls.inspector, UI_CHECKBOX, "Collision");
	controls.stop_player = UI_Add (controls.inspector, UI_CHECKBOX, "Stop Player");
	controls.script_label = UI_Add (controls.inspector, UI_LABEL, "World script (.qs):");
	controls.script_edit = UI_Add (controls.inspector, UI_LINE_EDIT, "");
	controls.inspector_hint = UI_Add (controls.inspector, UI_LABEL, "I: hide inspector");
	if (!heading || !controls.inspector_selection || !controls.collision || !controls.stop_player || !controls.script_label || !controls.script_edit || !controls.inspector_hint)
	{ EditorControls_SetActive (false); return; }
	UI_SetRect (heading, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,6,-8,18});
	UI_SetRect (controls.inspector_selection, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,22,-8,34});
	UI_SetRect (controls.collision, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,42,-8,66});
	UI_SetRect (controls.stop_player, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,42,-8,66});
	UI_SetRect (controls.script_label, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,35,-8,47});
	UI_SetRect (controls.script_edit, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,49,-8,72});
	UI_SetRect (controls.inspector_hint, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,76,-8,88});
	UI_SetAction (controls.collision, EditorControls_CollisionAction, NULL);
	UI_SetAction (controls.stop_player, EditorControls_StopPlayerAction, NULL);
	UI_SetVisible (controls.stop_player, false);
	UI_SetEvent (controls.script_edit, EditorControls_ScriptEvent, NULL);
	UI_SetAction (controls.script_edit, EditorControls_ScriptAction, NULL);
	UI_SetVisible (controls.script_label, false); UI_SetVisible (controls.script_edit, false);
	controls.light_label = UI_Add (controls.inspector, UI_LABEL, "Light RGB (0-255):");
	controls.light_swatch = UI_Add (controls.inspector, UI_CUSTOM, "");
	if (!controls.light_label || !controls.light_swatch) { EditorControls_SetActive (false); return; }
	UI_SetRect (controls.light_label, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,35,-8,47});
	UI_SetRect (controls.light_swatch, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,129,-8,149});
	UI_SetDraw (controls.light_swatch, EditorControls_LightSwatch, NULL);
	UI_SetMouseFilter (controls.light_swatch, UI_MOUSE_IGNORE);
	UI_SetVisible (controls.light_label, false); UI_SetVisible (controls.light_swatch, false);
	static const char *const channel_names[] = {"Red:", "Green:", "Blue:"};
	for (unsigned i = 0; i < 3; ++i)
	{
		controls.light_labels[i] = UI_Add (controls.inspector, UI_LABEL, channel_names[i]);
		controls.light_fields[i] = UI_Add (controls.inspector, UI_LINE_EDIT, "");
		if (!controls.light_labels[i] || !controls.light_fields[i]) { EditorControls_SetActive (false); return; }
		float top = 49 + i * 26;
		UI_SetRect (controls.light_labels[i], (ui_edges_t){0,0,0,0}, (ui_edges_t){8,top,64,top+22});
		UI_SetRect (controls.light_fields[i], (ui_edges_t){0,0,1,0}, (ui_edges_t){66,top,-16,top+22});
		UI_SetEvent (controls.light_fields[i], EditorControls_LightEvent, (void *)(uintptr_t)i);
		UI_SetAction (controls.light_fields[i], EditorControls_LightAction, (void *)(uintptr_t)i);
		UI_SetVisible (controls.light_labels[i], false); UI_SetVisible (controls.light_fields[i], false);
	}
	controls.model_add_label=UI_Add(controls.inspector,UI_LABEL,"Place static model:");
	controls.model_add_path=UI_Add(controls.inspector,UI_LINE_EDIT,"progs/");
	controls.model_add=UI_Add(controls.inspector,UI_BUTTON,"Add model ahead of view");
	if(!controls.model_add_label || !controls.model_add_path || !controls.model_add){EditorControls_SetActive(false);return;}
	UI_SetRect(controls.model_add_label,(ui_edges_t){0,0,1,0},(ui_edges_t){8,78,-8,90});
	UI_SetRect(controls.model_add_path,(ui_edges_t){0,0,1,0},(ui_edges_t){8,92,-8,114});
	UI_SetRect(controls.model_add,(ui_edges_t){0,0,1,0},(ui_edges_t){8,116,-8,138});
	UI_SetAction(controls.model_add,EditorControls_AddModel,NULL);
	UI_SetAction(controls.model_add_path,EditorControls_AddModel,NULL);
	static const char *const model_names[]={"Model path:","Origin: X Y Z","Angles: pitch yaw roll","Scale:","Skin:","Map colour R G B (0-255):"};
	for(unsigned i=0;i<6;++i)
	{
		controls.model_labels[i]=UI_Add(controls.inspector,UI_LABEL,model_names[i]);
		controls.model_fields[i]=UI_Add(controls.inspector,UI_LINE_EDIT,"");
		if(!controls.model_labels[i] || !controls.model_fields[i]){EditorControls_SetActive(false);return;}
		float top=i<5?146+i*40:378; /* the colour is under the On the map box */
		UI_SetRect(controls.model_labels[i],(ui_edges_t){0,0,1,0},(ui_edges_t){8,top,-8,top+12});
		UI_SetRect(controls.model_fields[i],(ui_edges_t){0,0,1,0},(ui_edges_t){8,top+14,-8,top+36});
		UI_SetEvent(controls.model_fields[i],EditorControls_ModelEvent,(void *)(uintptr_t)i);
		UI_SetAction(controls.model_fields[i],EditorControls_ModelAction,(void *)(uintptr_t)i);
		UI_SetVisible(controls.model_labels[i],false);UI_SetVisible(controls.model_fields[i],false);
	}
	UI_SetVisible(controls.model_add_label,false);UI_SetVisible(controls.model_add_path,false);UI_SetVisible(controls.model_add,false);
	/* Under the model's fields: whether the Tab map draws it. */
	controls.automap = UI_Add (controls.inspector, UI_CHECKBOX, "On the map");
	if (!controls.automap) { EditorControls_SetActive (false); return; }
	UI_SetRect (controls.automap, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,348,-8,372});
	UI_SetAction (controls.automap, EditorControls_AutomapAction, NULL);
	UI_SetVisible (controls.automap, false);
	/* Under those: whether it is a character, an entity of the game, and not compiled into the map. */
	controls.character = UI_Add (controls.inspector, UI_CHECKBOX, "Character (game entity)");
	if (!controls.character) { EditorControls_SetActive (false); return; }
	UI_SetRect (controls.character, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,418,-8,442});
	UI_SetAction (controls.character, EditorControls_CharacterAction, NULL);
	UI_SetTooltip (controls.character, "Spawned when the map starts, as an entity the game code can find, move and have speak, instead of being compiled into the map. Its face can move with a voice line. Scripts find it by its classname, quiver_character, or a targetname.");
	UI_SetVisible (controls.character, false);
	controls.properties = UI_Add (controls.inspector, UI_VBOX, "");
	if (!controls.properties) { EditorControls_SetActive (false); return; }
	UI_SetPadding (controls.properties, 0); UI_SetSpacing (controls.properties, 2);
	for (unsigned i = 0; i < EDITOR_PROPERTY_ROWS; ++i)
	{
		editor_property_row_t *row = &controls.property_rows[i];
		row->row = UI_Add (controls.properties, UI_HBOX, "");
		row->label = row->row ? UI_Add (row->row, UI_LABEL, "") : NULL;
		row->edit = row->row ? UI_Add (row->row, UI_LINE_EDIT, "") : NULL;
		if (!row->label || !row->edit) { EditorControls_SetActive (false); return; }
		row->entity = -1; row->key[0] = 0;
		UI_SetPadding (row->row, 0); UI_SetSpacing (row->row, 4);
		UI_SetMinSize (row->row, 0, EDITOR_PROPERTY_ROW_HEIGHT - 2); UI_SetMinSize (row->label, 100, 0);
		UI_SetExpand (row->edit, true, false);
		UI_SetAction (row->edit, EditorControls_PropertyAction, (void *)(uintptr_t)i);
		UI_SetVisible (row->row, false);
	}
	controls.property_count = 0;
	controls.inspector_open = true;
	UI_SetVisible (controls.inspector, false);
	controls.view = -1; controls.width = controls.height = -1;
}
void EditorControls_SetActive (qboolean active)
{
	if (active) { EditorControls_Create (); EditorControls_Update (0, 0); return; }
	EditorDialogs_Reset (); EditorNodePanels_Destroy ();
	UI_Destroy (controls.context); memset (&controls, 0, sizeof (controls)); controls.view = -1; controls.scale = 1;
}
/* Open the menu with this title, for the console and key bindings; NULL or
 * an unknown title closes whichever is open. */
qboolean EditorControls_OpenMenu (const char *title)
{
	if (!controls.context) return false;
	ui_control_t *open = UI_GetModal (controls.context);
	if (open && UI_IsMenuOpen (open)) UI_CloseMenu (open);
	if (!title) return false;
	for (int i = 0; i < controls.menu_count; ++i)
	{
		const char *a = UI_GetText (controls.menus[i]), *b = title;
		while (*a && *b && q_tolower ((unsigned char)*a) == q_tolower ((unsigned char)*b)) { ++a; ++b; }
		if (!*a && !*b) return UI_OpenMenu (controls.menus[i]);
	}
	return false;
}
void EditorControls_SetChrome (const editor_chrome_t *sizes)
{
	chrome = sizes ? *sizes : default_chrome;
	chrome.menu_height = q_max (0.0f, chrome.menu_height); chrome.status_height = q_max (0.0f, chrome.status_height);
	chrome.tool_width = q_max (0.0f, chrome.tool_width); chrome.inspector_width = q_max (0.0f, chrome.inspector_width);
	chrome.toolbar_height = q_max (0.0f, chrome.toolbar_height);
}
void EditorControls_CancelInput (void)
{
	if (!controls.context) return;
	for (int button = 1; button <= 3; ++button)
		if (controls.captured & (1u << button)) UI_MouseButton (controls.context, button, false, -1, -1);
	controls.captured = false; controls.inspector_press_valid = false; UI_Focus (controls.context, NULL);
}
qboolean EditorControls_ToggleInspector (void)
{
	if (!controls.context) return false;
	controls.inspector_open = !controls.inspector_open;
	controls.width = -1;
	return true;
}
qboolean EditorControls_InspectorOpen (void) { return controls.context && controls.inspector_open; }
qboolean EditorControls_NodePanelsShown (void) { return controls.context && controls.panels && UI_IsVisible (controls.hierarchy); }
void EditorControls_Update (int x, int y)
{
	if (!controls.context) return;
	/* The scale follows the window, and the font can change with the game. */
	const float scale = EditorUI_Scale ();
	if (scale != controls.scale) { controls.scale = scale; controls.width = -1; }
	const float line_height = EditorControls_LineHeight ();
	if (line_height != controls.theme.line_height)
	{
		controls.theme.line_height = line_height;
		UI_SetTheme (controls.context, &controls.theme); controls.width = -1;
	}
	const float units_wide = glwidth / scale, units_high = glheight / scale;
	editor_inspector_state_t selection; EditorUI_GetInspectorState (&selection);
	/* A wide window docks the inspector beside the scene and keeps it there
	 * whatever is selected, so the scene does not change size with the
	 * selection. A narrow one floats it over the scene while it has something
	 * to show, and drops the tool strip; the Tools menu still has the tools. */
	const qboolean roomy = units_wide >= chrome.dock_min_width;
	const qboolean strip_visible = roomy && chrome.tool_width > 0 && controls.panels;
	const qboolean toolbar_visible = roomy && chrome.toolbar_height > 0;
	const float top_edge = chrome.menu_height + (toolbar_visible ? chrome.toolbar_height : 0);
	controls.docked = roomy && chrome.inspector_width > 0;
	/* The dock's tab follows what was chosen last: a node, or something of the map. */
	const editor_node_id_t node = EditorNodeInspector_Selected ();
	int tab = controls.tab;
	if (node != controls.last_node) { tab = node != EDITOR_NODE_NONE ? 0 : 1; controls.last_node = node; }
	if ((selection.kind != controls.selection.kind || selection.index != controls.selection.index) && selection.kind != EDITOR_INSPECT_NONE) tab = 1;
	if (tab != controls.tab || (controls.panels && EditorNodePanels_Tab () != tab)) { controls.tab = tab; if (controls.panels) EditorNodePanels_SetTab (tab); controls.width = -1; }
	const qboolean map_tab = !controls.panels || !controls.docked || controls.tab == 1;
	qboolean panel_visible = controls.inspector_open && units_high >= 200 && (controls.docked || ((selection.supported || node != EDITOR_NODE_NONE) && units_wide >= 320));
	qboolean selection_changed = selection.kind != controls.selection.kind || selection.index != controls.selection.index ||
		(selection.kind == EDITOR_INSPECT_MULTIPLE && selection.count != controls.selection.count);
	if (selection_changed)
	{
		qboolean editing_model=false;for(unsigned i=0;i<6;++i)editing_model|=UI_GetFocus(controls.context)==controls.model_fields[i];
		for (unsigned i = 0; i < 3; ++i) editing_model |= UI_GetFocus (controls.context) == controls.light_fields[i];
		if (UI_GetFocus (controls.context) == controls.script_edit || editing_model) UI_Focus (controls.context, NULL);
		static const char *const names[] = {"Nothing selected", "Brush", "World sector", "prop_static", "prop_dynamic", "prop_movable", "Light", "Static model"};
		char label[96];
		if (selection.kind == EDITOR_INSPECT_NONE) q_strlcpy (label, names[0], sizeof (label));
		else if (selection.kind == EDITOR_INSPECT_MULTIPLE) q_snprintf (label, sizeof (label), "%d items selected", selection.count);
		else q_snprintf (label, sizeof (label), "%s %d", names[selection.kind], selection.index);
		UI_SetText (controls.inspector_selection, label);
		UI_SetVisible (controls.collision, selection.kind == EDITOR_INSPECT_STATIC || selection.kind == EDITOR_INSPECT_MODEL);
		UI_SetVisible (controls.stop_player, selection.kind == EDITOR_INSPECT_MOVABLE);
		qboolean show_script = (selection.kind == EDITOR_INSPECT_WORLD || selection.kind == EDITOR_INSPECT_BRUSH) && selection.script_supported;
		UI_SetVisible (controls.script_label, show_script);
		UI_SetVisible (controls.script_edit, show_script);
		UI_SetText (controls.inspector_hint, show_script ? "Enter: save   I: hide" : "I: hide inspector");
		controls.width = -1;
	}
	qboolean show_light = selection.kind == EDITOR_INSPECT_LIGHT && selection.light_color_supported;
	UI_SetVisible (controls.light_label, show_light); UI_SetVisible (controls.light_swatch, show_light);
	for (unsigned i = 0; i < 3; ++i)
	{
		UI_SetVisible (controls.light_labels[i], show_light); UI_SetVisible (controls.light_fields[i], show_light);
		if (show_light && UI_GetFocus (controls.context) != controls.light_fields[i])
		{
			char value[64]; q_snprintf (value, sizeof (value), "%.9g", selection.light_color[i] * 255);
			if (strcmp (UI_GetText (controls.light_fields[i]), value)) UI_SetText (controls.light_fields[i], value);
		}
	}
	qboolean show_model=selection.kind==EDITOR_INSPECT_MODEL && selection.model_supported;
	UI_SetVisible (controls.automap, show_model); UI_SetVisible (controls.character, show_model);
	/* Only a model compiled into the map can be drawn on the Tab map. */
	UI_SetEnabled (controls.automap, !selection.model.character); UI_SetEnabled (controls.model_fields[5], !selection.model.character);
	if (show_model)
	{
		char label[96]; q_snprintf (label, sizeof (label), "%s %d", selection.model.character ? "Character" : "Static model", selection.index);
		if (strcmp (UI_GetText (controls.inspector_selection), label)) UI_SetText (controls.inspector_selection, label);
	}
	UI_SetVisible(controls.model_add_label,selection.model_supported);UI_SetVisible(controls.model_add_path,selection.model_supported);
	UI_SetVisible(controls.model_add,selection.model_supported);
	for(unsigned i=0;i<6;++i)
	{
		UI_SetVisible(controls.model_labels[i],show_model);UI_SetVisible(controls.model_fields[i],show_model);
		if(show_model && UI_GetFocus(controls.context)!=controls.model_fields[i])
		{
			char value[256];
			if(i==0)q_strlcpy(value,selection.model.model,sizeof(value));
			else if(i==1)q_snprintf(value,sizeof(value),"%.9g %.9g %.9g",selection.model.origin[0],selection.model.origin[1],selection.model.origin[2]);
			else if(i==2)q_snprintf(value,sizeof(value),"%.9g %.9g %.9g",selection.model.angles[0],selection.model.angles[1],selection.model.angles[2]);
			else if(i==3)q_snprintf(value,sizeof(value),"%.9g",selection.model.modelscale);
			else if(i==5)
			{
				const int c=selection.model.automap_color;
				if(c<0)value[0]=0;else q_snprintf(value,sizeof(value),"%d %d %d",c>>16&255,c>>8&255,c&255);
			}
			else q_snprintf(value,sizeof(value),"%d",selection.model.skin);
			if(strcmp(UI_GetText(controls.model_fields[i]),value))UI_SetText(controls.model_fields[i],value);
		}
	}
	{
		float add_top = show_light ? 178 : 78;
		UI_SetRect (controls.model_add_label, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,add_top,-8,add_top+12});
		UI_SetRect (controls.model_add_path, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,add_top+14,-8,add_top+36});
		UI_SetRect (controls.model_add, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,add_top+38,-8,add_top+60});
		float height = show_model ? 468 : show_light ? (selection.model_supported ? 266 : 186) : selection.model_supported ? 166 : 102;
		const float top = chrome.menu_height + 4;
		height = q_min (height, units_high - top - chrome.status_height - 4);
		if (controls.docked)
			UI_SetRect (controls.inspector, (ui_edges_t){1,0,1,1}, (ui_edges_t){-chrome.inspector_width, top_edge + (controls.panels ? 24 : 0), 0, -chrome.status_height});
		else UI_SetRect (controls.inspector, (ui_edges_t){1,0,1,0}, (ui_edges_t){-224, top, -4, top + height});
		float hint = show_model ? 448 : show_light ? (selection.model_supported ? 246 : 158) : selection.model_supported ? 146 : 76;
		UI_SetRect (controls.inspector_hint, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,hint,-8,hint+12});
		/* The list of properties follows whatever fields the selection has of its own. */
		const float properties_height = EditorControls_RefreshProperties ();
		UI_SetVisible (controls.properties, properties_height > 0);
		UI_SetRect (controls.properties, (ui_edges_t){0,0,1,0}, (ui_edges_t){8,hint+20,-8,hint+20+properties_height});
		if (!controls.docked && properties_height > 0)
			UI_SetRect (controls.inspector, (ui_edges_t){1,0,1,0}, (ui_edges_t){-224, top, -4, top + q_min (height + properties_height + 12, units_high - top - chrome.status_height - 4)});
		UI_SetText (controls.inspector_hint, selection.model_supported || show_light ? "Enter: apply  I: hide" : "I: hide inspector");
		controls.width = -1;
	}
	controls.selection = selection;
	if (UI_GetFocus (controls.context) != controls.script_edit && strcmp (UI_GetText (controls.script_edit), selection.world_script))
		UI_SetText (controls.script_edit, selection.world_script);
	UI_SetChecked (controls.collision, selection.collision_enabled);
	UI_SetChecked (controls.stop_player, selection.stop_player);
	UI_SetChecked (controls.automap, selection.automap_enabled);
	UI_SetChecked (controls.character, selection.kind == EDITOR_INSPECT_MODEL && selection.model.character);
	if ((panel_visible && map_tab) != controls.inspector_visible)
	{
		UI_SetVisible (controls.inspector, panel_visible && map_tab);
		controls.inspector_visible = panel_visible && map_tab;
		controls.width = -1;
	}
	int view = (int)EditorUI_GetView ();
	if (view != controls.view)
	{
		for (int i = 0; i < 4; ++i) UI_SetChecked (controls.views[i], i == view);
		controls.view = view;
	}
	/* Bars and panels. */
	UI_SetRect (controls.menubar, (ui_edges_t){0, 0, 1, 0}, (ui_edges_t){0, 0, 0, chrome.menu_height});
	UI_SetRect (controls.tools, (ui_edges_t){0, 0, 1, 0}, (ui_edges_t){0, chrome.menu_height, 0, chrome.menu_height + chrome.toolbar_height});
	UI_SetRect (controls.status, (ui_edges_t){0, 1, 1, 1}, (ui_edges_t){0, -chrome.status_height, 0, 0});
	UI_SetVisible (controls.tools, toolbar_visible);
	if (controls.panels)
	{
		UI_SetRect (controls.hierarchy, (ui_edges_t){0, 0, 0, 1}, (ui_edges_t){0, top_edge, chrome.tool_width, -chrome.status_height});
		UI_SetRect (controls.node_inspector, (ui_edges_t){1, 0, 1, 1}, (ui_edges_t){-chrome.inspector_width, top_edge, 0, -chrome.status_height});
		UI_SetVisible (controls.hierarchy, strip_visible);
		UI_SetVisible (controls.node_inspector, controls.docked && panel_visible);
		EditorNodePanels_Update ();
	}
	UI_SetVisible (controls.bar, units_wide >= 600 && units_high >= 80);
	/* Menu items and tool buttons follow their actions' state. Enabling is
	 * only touched on a change, since disabling drops focus and hover. */
	for (int i = 0; i < controls.menu_item_count; ++i)
	{
		const editor_action_t *action = controls.menu_actions[i];
		const qboolean enabled = EditorActions_Enabled (action), shown = *action->label != 0;
		if (enabled != UI_IsEnabled (controls.menu_items[i])) UI_SetEnabled (controls.menu_items[i], enabled);
		UI_SetChecked (controls.menu_items[i], EditorActions_Checked (action));
		/* A label can change, as a recent map's does; an empty one hides the item. */
		if (strcmp (UI_GetText (controls.menu_items[i]), action->label)) UI_SetText (controls.menu_items[i], action->label);
		if (shown != controls.menu_shown[i]) { UI_SetVisible (controls.menu_items[i], shown); controls.menu_shown[i] = shown; }
	}
	for (int i = 0; i < controls.menu_item_count; ++i)
	{
		/* Each rule once, at the first item of its group. */
		ui_control_t *above = controls.menu_rule[i];
		if (!above || (i && controls.menu_rule[i - 1] == above)) continue;
		qboolean any = false;
		for (int j = i; j < controls.menu_item_count; ++j) if (controls.menu_rule[j] == above) any |= controls.menu_shown[j];
		if (any != UI_IsVisible (above)) UI_SetVisible (above, any);
	}
	{
		const editor_ui_adapter_t *api = EditorUI_Adapter ();
		char title[112] = "";
		if (api->document_name)
		{
			const char *name = api->document_name (api->context);
			q_snprintf (title, sizeof (title), "    %s%s", name && *name ? name : "untitled", api->document_dirty && api->document_dirty (api->context) ? " *" : "");
		}
		if (strcmp (UI_GetText (controls.document), title)) UI_SetText (controls.document, title);
	}
	EditorDialogs_Update ();
	for (int i = 0; i < EDITOR_TOOL_BUTTONS; ++i)
	{
		const qboolean enabled = EditorActions_Enabled (controls.tool_actions[i]);
		if (enabled != UI_IsEnabled (controls.tool_buttons[i])) UI_SetEnabled (controls.tool_buttons[i], enabled);
		UI_SetChecked (controls.tool_buttons[i], EditorActions_Checked (controls.tool_actions[i]));
	}
	/* The status bar: the current message, and the view and selection line. */
	char info[256]; EditorUI_GetInfo (info, sizeof (info));
	const char *message = EditorUI_GetStatus ();
	if (strcmp (UI_GetText (controls.status_message), message)) UI_SetText (controls.status_message, message);
	if (strcmp (UI_GetText (controls.status_info), info)) UI_SetText (controls.status_info, info);
	UI_Layout (controls.context, units_wide, units_high);
	controls.width = glwidth; controls.height = glheight;
	/* The scene gets what the bars and panels leave. */
	const float left = strip_visible ? chrome.tool_width : 0, right = units_wide - (controls.docked && panel_visible ? chrome.inspector_width : 0);
	const float viewport[4] = {EditorControls_Pixel (left), EditorControls_Pixel (top_edge),
		EditorControls_Pixel (right) - EditorControls_Pixel (left), EditorControls_Pixel (units_high - chrome.status_height) - EditorControls_Pixel (top_edge)};
	EditorUI_SetViewport (viewport);
	UI_SetTime (controls.context, realtime);
	UI_MouseMove (controls.context, x / scale, y / scale);
}
qboolean EditorControls_MouseButton (int button, qboolean down, int x, int y)
{
	if (!controls.context || button < 1 || button > 3) return false;
	unsigned int mask = 1u << button;
	if (down)
	{
		if (button == 1)
		{
			ui_control_t *hover = UI_GetHover (controls.context);
			controls.inspector_press_valid = (hover == controls.collision || hover == controls.stop_player || hover == controls.automap || hover == controls.character) && controls.inspector_visible;
			if (controls.inspector_press_valid) controls.inspector_press = controls.selection;
		}
		qboolean handled = UI_MouseButton (controls.context, button, true, x / controls.scale, y / controls.scale);
		if (handled) controls.captured |= mask;
		else if (button == 1) UI_Focus (controls.context, NULL);
		return handled;
	}
	if (!(controls.captured & mask)) return false;
	controls.inspector_release = button == 1;
	UI_MouseButton (controls.context, button, false, x / controls.scale, y / controls.scale);
	controls.inspector_release = false;
	if (button == 1) controls.inspector_press_valid = false;
	controls.captured &= ~mask; return true;
}
qboolean EditorControls_Scroll (int x, int y, float delta)
{
	if (!controls.context) return false;
	const float ux = x / controls.scale, uy = y / controls.scale;
	if (UI_Scroll (controls.context, ux, uy, 0, delta)) return true;
	if (controls.inspector_visible)
	{
		ui_rect_t r = UI_GetRect (controls.inspector);
		if (ux >= r.x && uy >= r.y && ux < r.x + r.width && uy < r.y + r.height) return true;
	}
	for (int i = 0; controls.panels && i < 2; ++i)
	{
		ui_control_t *panel = i ? controls.node_inspector : controls.hierarchy;
		ui_rect_t r = UI_GetRect (panel);
		if (UI_IsVisible (panel) && ux >= r.x && uy >= r.y && ux < r.x + r.width && uy < r.y + r.height) return true;
	}
	return false;
}
qboolean EditorControls_Key (int key, qboolean down, qboolean ctrl, qboolean shift)
{
	if (!controls.context) return false;
	qboolean text = UI_WantsText (controls.context), modal = UI_GetModal (controls.context) != NULL;
	ui_key_t mapped;
	switch (key)
	{
	case K_TAB: if (!ctrl && !modal) return false; mapped = UI_KEY_TAB; break;
	case K_ENTER: case K_KP_ENTER: mapped = UI_KEY_ENTER; break;
	case K_SPACE: mapped = UI_KEY_SPACE; break;
	case K_LEFTARROW: if (!text && !modal) return false; mapped = UI_KEY_LEFT; break;
	case K_RIGHTARROW: if (!text && !modal) return false; mapped = UI_KEY_RIGHT; break;
	case K_UPARROW: if (!text && !modal) return false; mapped = UI_KEY_UP; break;
	case K_DOWNARROW: if (!text && !modal) return false; mapped = UI_KEY_DOWN; break;
	case K_HOME: if (!text && !modal) return false; mapped = UI_KEY_HOME; break;
	case K_END: if (!text && !modal) return false; mapped = UI_KEY_END; break;
	case K_BACKSPACE: if (!text && !modal) return false; mapped = UI_KEY_BACKSPACE; break;
	case K_DEL: if (!text && !modal) return false; mapped = UI_KEY_DELETE; break;
	case K_PGUP: if (!modal) return false; mapped = UI_KEY_PAGE_UP; break;
	case K_PGDN: if (!modal) return false; mapped = UI_KEY_PAGE_DOWN; break;
	default: return text || modal;
	}
	return UI_Key (controls.context, mapped, down, shift);
}
qboolean EditorControls_Cancel (void)
{
	if (!controls.context) return false;
	if (UI_CanCancel (controls.context))
	{
		qboolean handled = UI_Key (controls.context, UI_KEY_ESCAPE, true, false);
		controls.escape_capture = handled; return handled;
	}
	if (UI_WantsText (controls.context))
	{
		/* Escape gives up what was typed in a node's field. */
		if (controls.panels) EditorNodePanels_CancelEdit ();
		UI_Focus (controls.context, NULL); return true;
	}
	return false;
}
void EditorControls_EscapeReleased (void)
{
	if (controls.context && controls.escape_capture) UI_Key (controls.context, UI_KEY_ESCAPE, false, false);
	controls.escape_capture = false;
}
qboolean EditorControls_BlocksEditor (void)
{ return controls.context && (UI_GetModal (controls.context) != NULL || UI_WantsText (controls.context)); }
qboolean EditorControls_WantsText (void) { return controls.context && UI_WantsText (controls.context); }
qboolean EditorControls_TextInput (const char *utf8) { return controls.context && UI_TextInput (controls.context, utf8); }
void EditorControls_Draw (cb_context_t *cbx)
{
	if (!controls.context) return;
	controls.cbx = cbx; UI_Draw (controls.context); controls.cbx = NULL;
}
