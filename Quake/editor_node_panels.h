/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The node document in the editor's GUI, as a Hierarchy panel and an
 * Inspector of component cards: the whole flow with the mouse, from placing
 * a node in the world to giving it its components and values. Built on the
 * retained controls of ui_control.h and nothing of the engine, so the tests
 * drive it headless.
 *
 * The node itself is the object (as a scene object is in other editors): its
 * card is "Node", with its name and parent. Each component it has is a card
 * below, with a fold arrow, its title and a remove button. A PhysicsJoint's
 * card is titled by its type: Hinge Joint (revolute), Slider Joint
 * (prismatic), Fixed Joint. "Add Component" adds a component with its
 * defaults, or a preset: Hinge, Slider and Fixed Joint add a PhysicsJoint of
 * that type and an Interactable (and a Transform) if the node lacks them, so
 * the grab path stays Interactable + PhysicsJoint and the document has no
 * Hinge component of its own.
 *
 * Every edit goes through editor_node_fields' checks and is one step of the
 * editor's undo history (editor_node_ui.h): a typed value when it is
 * committed (Enter or leaving the field; Escape gives it up), a choice from
 * a dropdown, a checkbox, a component added or removed, and a whole drag of
 * a number's label (scrubbing). */
#ifndef QUIVER_EDITOR_NODE_PANELS_H
#define QUIVER_EDITOR_NODE_PANELS_H

#include "editor_node.h"
#include "ui_control.h"

#define EDITOR_NODE_PANELS_MODELS	256
#define EDITOR_NODE_PANELS_PATH		64
#define EDITOR_NODE_PANELS_TEMPLATES 64

typedef struct
{
	void *user;
	/* Drawing, in the same interface units as the controls. Required. */
	void (*rect) (void *user, ui_rect_t rect, ui_rect_t clip, ui_color_t color);
	void (*text) (void *user, float x, float y, const char *text, ui_rect_t clip, ui_color_t color);
	float (*text_width) (void *user, const char *text);
	float (*line_height) (void *user); /* of the text, in units */
	/* The status line. */
	void (*status) (void *user, const char *text);
	/* Where a node made with "Create Node" goes: in front of the view,
	 * snapped to the grid. False: at the world's origin. */
	bool (*place) (void *user, float origin[3]);
	/* The Hierarchy chose a node (or none): the map's own selection is let go. */
	void (*selected) (void *user, editor_node_id_t id);
	/* Model paths to pick from, at most max; how many. Optional. */
	size_t (*models) (void *user, char paths[][EDITOR_NODE_PANELS_PATH], size_t max);
	/* Template names to place, at most max; how many. Optional. */
	size_t (*templates) (void *user, char names[][EDITOR_NODE_PANELS_PATH], size_t max);
	/* Place a template's node at `origin`; its id or EDITOR_NODE_NONE. Optional. */
	editor_node_id_t (*place_template) (void *user, const char *name, const float origin[3]);
	/* Save a node as a template of a name; false with the reason as the status. Optional. */
	bool (*save_template) (void *user, editor_node_id_t id, const char *name);
	/* Brush refs a Geometry can point at: "worldspawn", "*N" and the names of
	 * referencable brushes and groups. At most max; how many. Optional. */
	size_t (*brush_refs) (void *user, char names[][EDITOR_NODE_PANELS_PATH], size_t max);
	/* A second tab on the Inspector's title, such as the map's own
	 * properties, which the caller shows over the cards while it is chosen
	 * (EditorNodePanels_SetTab). `tab` is told of a click on either. Optional. */
	const char *other_tab;
	void (*tab) (void *user, int tab);
} editor_node_panels_host_t;

/* Builds the panels into two containers the caller made and sizes (any
 * kind that places children by anchors, such as UI_PANEL); they fill them.
 * False if out of memory. Safe to call again after Destroy. */
bool EditorNodePanels_Create (ui_control_t *hierarchy, ui_control_t *inspector, const editor_node_panels_host_t *host);
/* Forgets the panels; the caller removes its containers. */
void EditorNodePanels_Destroy (void);
/* Brings the panels up to the document and the selection: once a frame,
 * before the controls are laid out. Rebuilds a panel only when what it shows
 * changed shape (nodes, parents, names, components, a fold), so a field
 * being typed in keeps its text and focus. */
void EditorNodePanels_Update (void);
/* Escape in a field: what was typed is given up, not committed. True if a
 * field of the panels had the focus. */
bool EditorNodePanels_CancelEdit (void);
/* Which tab of the Inspector's title is lit: 0 the cards, 1 the host's
 * other tab (the cards are hidden then). */
void EditorNodePanels_SetTab (int tab);
int EditorNodePanels_Tab (void);
/* Whether a scrub drag is under way. */
bool EditorNodePanels_Scrubbing (void);

/* Make a node, as the Hierarchy's menu does, one undo step, and select it:
 * with a Transform where host->place says (`in_view`), or with nothing at
 * all, under `parent` (EDITOR_NODE_NONE for the top). Its name is node_<n>,
 * unused. */
editor_node_id_t EditorNodePanels_CreateNode (bool in_view, editor_node_id_t parent);
/* Run one entry of the Add Component menu on the selected node: "Transform",
 * "Model", "Geometry", "Interactable", "Physics Joint", "Hinge", "Slider" or
 * "Fixed Joint". One undo step; false (with the reason as the status) if
 * nothing is selected, it has that component already, or the entry is
 * unknown. */
bool EditorNodePanels_AddComponent (const char *entry);

/* ---- For the tests and the host: the controls, to find where they are. ---- */
/* The text box of a field (editor_node_fields key) of the selected node, and
 * the handle that scrubs it: a part of a vector (0 x, 1 y, 2 z), or 0. */
ui_control_t *EditorNodePanels_FieldEdit (const char *key, int part);
ui_control_t *EditorNodePanels_ScrubHandle (const char *key, int part);
/* The dropdown button of a field such as "joint.type", and a checkbox's box. */
ui_control_t *EditorNodePanels_Dropdown (const char *key);
ui_control_t *EditorNodePanels_Checkbox (const char *key);
/* The Hierarchy's row of a node; NULL if it is not shown. */
ui_control_t *EditorNodePanels_Row (editor_node_id_t id);
/* Buttons: "create" (the Hierarchy's +), "add_component", "delete",
 * "save_template", "pick_model", "remove:<card title>", "fold:<card title>". */
ui_control_t *EditorNodePanels_Button (const char *name);
/* An item of whichever of the panels' menus is open, by its label. */
ui_control_t *EditorNodePanels_MenuItem (const char *label);
/* The titles of the cards shown, top to bottom; how many. */
size_t EditorNodePanels_Cards (const char *titles[], size_t max);

#endif
