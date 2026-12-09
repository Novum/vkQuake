/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the editor shows of the node document, and the actions on the selected
 * node. It works on the document it is given (the shared one, from
 * EditorNodeUI_Init); with none it shows nothing and does nothing. Nothing
 * here depends on the engine. */
#ifndef QUIVER_EDITOR_NODE_INSPECTOR_H
#define QUIVER_EDITOR_NODE_INSPECTOR_H

#include "editor_node.h"

#define EDITOR_NODE_LINES	  14
#define EDITOR_NODE_LINE_SIZE 96

void EditorNodeInspector_SetDocument (editor_document_t *doc);
/* The selected node; EDITOR_NODE_NONE for none. A node that is not in the
 * document selects nothing. */
void EditorNodeInspector_Select (editor_node_id_t id);
editor_node_id_t EditorNodeInspector_Selected (void);
/* Selects a node by its name; false, and the selection kept, if no node has it. */
bool EditorNodeInspector_SelectByName (const char *name);
/* Selects by a node's id, if the text is a number a node has, else by name. */
bool EditorNodeInspector_SelectByText (const char *text);

/* Give the selected node a component with the defaults of its type, and mark
 * the document changed. False if nothing is selected or it has one already. */
bool EditorNodeInspector_AddInteractable (void);
bool EditorNodeInspector_AddJoint (void);

/* The text of the panel: nothing (0 lines) if there are no nodes; else a
 * heading, the nodes (a window about the selected one, marked with '>'), then
 * the selected node's components. Returns how many lines were made. */
size_t EditorNodeInspector_Lines (char lines[][EDITOR_NODE_LINE_SIZE], size_t max);

#endif
