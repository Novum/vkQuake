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
/* Whether `doc` is it (without making it). */
bool EditorNodeUI_IsDocument (const editor_document_t *doc);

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

/* Place a template's nodes (editor_node_template.h) from its file text at
 * `origin`, as one undo step, and select its root: the root's id, or
 * EDITOR_NODE_NONE (nothing changed) if the text is no template. */
editor_node_id_t EditorNodeUI_PlaceTemplate (const char *name, const char *text, size_t length, const float origin[3], editor_node_id_t parent);
/* A name no node has: node_<n>. */
void EditorNodeUI_UniqueName (char *out, size_t size);
/* A free point node anywhere (not tied to worldspawn), with only a Transform.
 * It is selected. One undo step. */
editor_node_id_t EditorNodeUI_PlacePoint (const char *name, const float origin[3], editor_node_id_t parent);
/* Gives a node an Interactable and a PhysicsJoint of a type, with the
 * components' defaults. False if it has either. One undo step. */
bool EditorNodeUI_MakeGrabbable (editor_node_id_t id, editor_joint_type_t joint_type);
/* The same with no undo step, for a caller that makes its own. */
bool EditorNodeUI_AddGrabbable (editor_node_id_t id, editor_joint_type_t joint_type);
/* Sets one of the node's fields from text (editor_node_fields.h), checked; a
 * change is one undo step and marks the nodes changed. False, nothing
 * changed and `error` given why, if the text is refused. */
bool EditorNodeUI_SetField (editor_node_id_t id, const char *key, const char *text, char *error, size_t error_size, char *note, size_t note_size);
/* Moves a node's Transform origin (in the world) and marks the document
 * changed if it moved. False if the node has no Transform. Its joint's anchor
 * is relative to the origin, so the hinge moves with it. */
bool EditorNodeUI_SetOrigin (editor_node_id_t id, const float origin[3]);

/* ---- Undo ----
 * Node moves are steps of the editor's undo history, in the order they were
 * made among the map's own steps. The map's snapshots stay where they are
 * (editor.c); this keeps the node steps and the order of both. A step is a
 * node's origin before and after, so it costs nothing to keep and does not
 * copy the map. Any other change to the nodes (a node placed, a component
 * added, a field or parent set) is a step of the document's text before and
 * after: BeginStep before the change, EndStep after; a step that changed
 * nothing is not kept. The editor calls HistoryMapStep when it commits a map
 * change and HistoryPop when it undoes or redoes. */
#define EDITOR_NODE_HISTORY 32

typedef enum
{
	EDITOR_HISTORY_NONE, /* nothing to undo or redo */
	EDITOR_HISTORY_MAP,	 /* the map's own step: the editor undoes or redoes it */
	EDITOR_HISTORY_NODE, /* a node step, already undone or redone */
} editor_history_kind_t;

/* Like SetOrigin, and the move is one step of the undo history (and clears
 * what could be redone). Nothing is recorded if it did not move. */
bool EditorNodeUI_MoveOrigin (editor_node_id_t id, const float origin[3]);
/* Deletes a node as one undo step; its children take its parent (the
 * hierarchy is a relation). The selection is none if it was that node.
 * False, and nothing done, if there is no such node. */
bool EditorNodeUI_DeleteNode (editor_node_id_t id);
/* Removes a component the node has, as one undo step. False if it has none. */
bool EditorNodeUI_RemoveComponent (editor_node_id_t id, editor_component_type_t type);
/* Removes a script component the node has, as one undo step. */
bool EditorNodeUI_RemoveScript (editor_node_id_t id, const char *name);
/* The document's text now (malloc'd, or NULL), for EndStep. */
char *EditorNodeUI_BeginStep (void);
/* Takes BeginStep's text: if the document is different now, that is one undo
 * step, and the nodes are marked changed. Whether it was. */
bool EditorNodeUI_EndStep (char *before);
/* The map has a new undo step (and nothing can be redone). */
void EditorNodeUI_HistoryMapStep (void);
/* Takes the newest step to undo (or to redo) and says what it is. A node
 * step is carried out here, marks the nodes changed, selects the node it
 * changed (none if it is gone, as an undone creation) and gives it in `*node`;
 * for a map step the editor does it. NONE if there is no step. */
editor_history_kind_t EditorNodeUI_HistoryPop (bool redo, editor_node_id_t *node);
/* Forgets all steps: a new document. Clear and SetText do it. */
void EditorNodeUI_HistoryClear (void);

#endif
