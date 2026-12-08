/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QUIVER_EDITOR_NODE_INSPECTOR_H
#define QUIVER_EDITOR_NODE_INSPECTOR_H

#include "editor_node.h"

void EditorNodeInspector_SetDocument (editor_document_t *doc);
void EditorNodeInspector_Select (editor_node_id_t id);
void EditorNodeInspector_Draw (void);
void EditorNodeInspector_AddInteractable (void);
void EditorNodeInspector_AddJoint (void);

#endif

