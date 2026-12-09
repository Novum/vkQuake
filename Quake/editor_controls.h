/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Retained controls integrated into the map editor. Include after quakedef.h. */
#ifndef QUIVER_EDITOR_CONTROLS_H
#define QUIVER_EDITOR_CONTROLS_H

/* The editor shell: a menu bar across the top with a toolbar under it (the
 * tools and Play), the Hierarchy of nodes down the left, a status bar along
 * the bottom and the Inspector on the right (the node's component cards, and
 * a tab with the map's own properties), with the scene viewport in what is
 * left. Sizes are in interface units; tool_width is the Hierarchy's. A
 * window narrower than dock_min_width has no toolbar or Hierarchy, and
 * floats the map's inspector over the scene while something is selected
 * instead of docking it. A zero size leaves that part out. */
typedef struct
{
	float menu_height, status_height, tool_width, inspector_width, dock_min_width, toolbar_height;
} editor_chrome_t;
/* NULL restores the defaults. Takes effect at the next update. */
void EditorControls_SetChrome (const editor_chrome_t *sizes);
qboolean EditorControls_OpenMenu (const char *title);
/* The scene's context menu, at a place in window pixels. False if nothing
 * can be done there. */
qboolean EditorControls_OpenContextMenu (int x, int y);
/* Whether the pointer is over part of the shell, or a menu or dialog is open. */
qboolean EditorControls_PointerBusy (void);
void EditorControls_SetActive (qboolean active);
void EditorControls_CancelInput (void);
void EditorControls_Update (int x, int y);
qboolean EditorControls_ToggleInspector (void);
qboolean EditorControls_InspectorOpen (void);
/* Whether the Hierarchy is shown: the scene then has no node overlay of its own. */
qboolean EditorControls_NodePanelsShown (void);
qboolean EditorControls_MouseButton (int button, qboolean down, int x, int y);
qboolean EditorControls_Scroll (int x, int y, float delta);
qboolean EditorControls_Key (int key, qboolean down, qboolean ctrl, qboolean shift);
qboolean EditorControls_Cancel (void);
void EditorControls_EscapeReleased (void);
qboolean EditorControls_BlocksEditor (void);
qboolean EditorControls_WantsText (void);
qboolean EditorControls_TextInput (const char *utf8);
void EditorControls_Draw (cb_context_t *cbx);

#endif
