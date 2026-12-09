/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's one node document: the free point nodes of a map's
 * maps/<name>.nodes.json, edited beside the map and saved with it. Nothing
 * here depends on the engine, so the editor tests link it as it is. The files
 * are read and written by editor.c; this keeps the document, whether it has
 * changed since it was read or saved, and what the inspector shows. See
 * editor_node.h for what the components mean. */
#ifndef QUIVER_EDITOR_NODE_UI_H
#define QUIVER_EDITOR_NODE_UI_H

#include "editor_node.h"

/* Makes the shared document (empty) and gives it to the inspector. Safe to
 * call again. Shutdown frees it. */
void EditorNodeUI_Init (void);
void EditorNodeUI_Shutdown (void);
/* The document: the editor, the inspector and the save path all use it. */
editor_document_t *EditorNodeUI_Document (void);

/* Empties it, unselects, and says it is unchanged: the map changed. */
void EditorNodeUI_Clear (void);
/* Replaces it with a parsed nodes.json, unchanged; false, and nothing
 * replaced, if the text is not a node document. */
bool EditorNodeUI_SetText (const char *json, size_t length);
/* The document as nodes.json text, malloc'd. */
bool EditorNodeUI_GetText (char **out, size_t *length);

/* Whether it has changed since it was read or saved. */
bool EditorNodeUI_Dirty (void);
void EditorNodeUI_MarkDirty (void);
void EditorNodeUI_MarkSaved (void);

/* A free point node anywhere (not tied to worldspawn), with only a Transform.
 * It is selected. */
editor_node_id_t EditorNodeUI_PlacePoint (const char *name, const float origin[3], editor_node_id_t parent);
/* Gives a node an Interactable and a PhysicsJoint of a type, with the
 * components' defaults. False if it has either. */
bool EditorNodeUI_MakeGrabbable (editor_node_id_t id, editor_joint_type_t joint_type);
/* Moves a node's Transform origin (in the world) and marks the document
 * changed if it moved. False if the node has no Transform. Its joint's anchor
 * is relative to the origin, so the hinge moves with it. */
bool EditorNodeUI_SetOrigin (editor_node_id_t id, const float origin[3]);

#endif
